/*
 * Generate src/builtin_blocks.inc from src/builtin.jq.
 *
 * This parses the jq-coded builtins with the jq parser, and encodes the
 * instructions of each top-level definition, so that builtins_bind() can
 * rebuild only the definitions a program reaches, without parsing.
 *
 * Usage: builtin_gen < src/builtin.jq > src/builtin_blocks.inc
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef WIN32
#include <fcntl.h>
#include <io.h>
#endif
#include "jq.h"
#include "jv.h"
#include "bytecode.h"
#include "compile.h"
#include "jq_parser.h"
#include "locfile.h"

static void print_c_string(const char *s) {
  putchar('"');
  for (; *s; s++) {
    unsigned char c = *s;
    if (c == '"' || c == '\\')
      printf("\\%c", c);
    else if (c < 0x20 || c >= 0x7f)
      printf("\\%03o", c);
    else
      putchar(c);
  }
  putchar('"');
}

// Return the index of s in the table, adding it if missing.
static int intern(jv *table, jv *index, jv s) {
  jv i = jv_object_get(jv_copy(*index), jv_copy(s));
  if (jv_is_valid(i)) {
    jv_free(s);
    int n = jv_number_value(i);
    jv_free(i);
    return n;
  }
  jv_free(i);
  int n = jv_array_length(jv_copy(*table));
  *index = jv_object_set(*index, jv_copy(s), jv_number(n));
  *table = jv_array_append(*table, s);
  return n;
}

static int num(jv a, int i) {
  jv v = jv_array_get(jv_copy(a), i);
  int n = jv_number_value(v);
  jv_free(v);
  return n;
}

static void fail(const char *msg) {
  fprintf(stderr, "builtin_gen: %s\n", msg);
  exit(1);
}

#ifdef WIN32
int wmain(void) {
  /* Write LF line endings, as in the checked-in file */
  _setmode(_fileno(stdin), _O_BINARY);
  _setmode(_fileno(stdout), _O_BINARY);
#else
int main(void) {
#endif
  jv text = jv_string("");
  char buf[4096];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), stdin)) > 0)
    text = jv_string_append_buf(text, buf, n);
  if (ferror(stdin))
    fail("cannot read builtin.jq");

  jq_state *jq = jq_init();
  struct locfile *src = locfile_init(jq, "<builtin>", jv_string_value(text),
                                     jv_string_length_bytes(jv_copy(text)));
  block parsed;
  if (jq_parse_library(src, &parsed))
    fail("cannot parse builtin.jq");
  jv defs = block_encode_defs(parsed);
  block_free(parsed);
  locfile_free(src);
  jq_teardown(&jq);
  jv_free(text);

  jv symbols = jv_array(), symbol_index = jv_object();
  jv constants = jv_array(), constant_index = jv_object();
  int ndefs = jv_array_length(jv_copy(defs));
  jv keys = jv_array();
  jv_array_foreach(defs, i, def) {
    jv name = jv_object_get(jv_copy(def), jv_string("name"));
    jv nformals = jv_object_get(def, jv_string("nformals"));
    keys = jv_array_append(keys, jv_string_fmt("%s/%d", jv_string_value(name),
                                                (int)jv_number_value(nformals)));
    jv_free(name);
    jv_free(nformals);
  }

  printf("/* Generated from src/builtin.jq by src/builtin_gen.c; do not edit. */\n\n");
  printf("static const struct block_record builtin_records[] = {\n");
  jv defs_out = jv_array(), deps_out = jv_array();
  int first = 0;
  jv_array_foreach(defs, i, def) {
    jv key = jv_array_get(jv_copy(keys), i);
    jv records = jv_object_get(def, jv_string("records"));
    int n = jv_array_length(jv_copy(records));
    if (n > INT16_MAX)
      fail("too many instructions in a definition");
    printf("  /* %s */\n", jv_string_value(key));
    int deps_first = jv_array_length(jv_copy(deps_out));
    jv deps_seen = jv_object();
    jv_array_foreach(records, k, r) {
      int op = num(r, 0), nformals = num(r, 1), nactuals = num(r, 2);
      jv operand = jv_array_get(jv_copy(r), 3);
      int ref = num(r, 4), nsubfn = num(r, 5), narglist = num(r, 6);
      if (nformals < INT8_MIN || nformals > INT8_MAX ||
          nactuals < INT8_MIN || nactuals > INT8_MAX)
        fail("too many arguments");

      // An unbound call refers to the nearest earlier definition with the
      // same name and arity (see block_bind_referenced), or to a C-coded or
      // bytecoded builtin.
      if (op == CALL_JQ && ref < 0) {
        jv call = jv_string_fmt("%s/%d", jv_string_value(operand), nactuals);
        for (int j = i - 1; j >= 0; j--) {
          jv kj = jv_array_get(jv_copy(keys), j);
          int eq = jv_equal(kj, jv_copy(call));
          if (eq) {
            jv seen = jv_string_fmt("%d", j);
            if (!jv_object_has(jv_copy(deps_seen), jv_copy(seen))) {
              deps_seen = jv_object_set(deps_seen, seen, jv_true());
              deps_out = jv_array_append(deps_out, jv_number(j));
            } else {
              jv_free(seen);
            }
            break;
          }
        }
        jv_free(call);
      }

      // The operand is a symbol, or a constant wrapped in an array.
      int operand_i = -1;
      if (jv_get_kind(operand) == JV_KIND_STRING) {
        operand_i = intern(&symbols, &symbol_index, jv_copy(operand));
      } else if (jv_get_kind(operand) == JV_KIND_ARRAY) {
        jv c = jv_array_get(jv_copy(operand), 0);
        jv dumped = jv_dump_string(jv_copy(c), 0);
        jv parsed_back = jv_parse(jv_string_value(dumped));
        if (!jv_equal(parsed_back, jv_copy(c)))
          fail("a constant does not round-trip through JSON");
        jv_free(c);
        operand_i = intern(&constants, &constant_index, dumped);
      }
      if (operand_i > INT16_MAX)
        fail("too many symbols or constants");
      printf("  {%s, %d, %d, %d, %d, %d, %d},\n", opcode_describe(op)->name,
             nformals, nactuals, operand_i, ref, nsubfn, narglist);
      jv_free(operand);
    }
    jv_free(deps_seen);
    jv_free(records);
    defs_out = jv_array_append(defs_out, JV_ARRAY(key, jv_number(first), jv_number(n),
        jv_number(deps_first), jv_number(jv_array_length(jv_copy(deps_out)) - deps_first)));
    first += n;
  }
  printf("};\n\n");
  jv_free(defs);
  jv_free(keys);

  printf("static const char *const builtin_symbols[] = {\n");
  jv_array_foreach(symbols, i, s) {
    printf("  ");
    print_c_string(jv_string_value(s));
    printf(",\n");
    jv_free(s);
  }
  printf("};\n\n");

  printf("static const char *const builtin_constants[] = {\n");
  jv_array_foreach(constants, i, s) {
    printf("  ");
    print_c_string(jv_string_value(s));
    printf(",\n");
    jv_free(s);
  }
  printf("};\n\n");

  // Each definition lists the earlier definitions it calls directly.
  printf("static const uint16_t builtin_deps[] = {");
  jv_array_foreach(deps_out, i, d) {
    printf("%s%d", i == 0 ? "\n  " : i % 16 ? ", " : ",\n  ", (int)jv_number_value(d));
    jv_free(d);
  }
  printf("\n};\n\n");

  printf("#define BUILTIN_DEFS %d\n", ndefs);
  printf("static const struct {\n");
  printf("  const char *key; /* name/arity */\n");
  printf("  int first, n;    /* range in builtin_records */\n");
  printf("  int deps, ndeps; /* range in builtin_deps */\n");
  printf("} builtin_defs[BUILTIN_DEFS] = {\n");
  jv_array_foreach(defs_out, i, d) {
    jv key = jv_array_get(jv_copy(d), 0);
    printf("  {");
    print_c_string(jv_string_value(key));
    printf(", %d, %d, %d, %d},\n", num(d, 1), num(d, 2), num(d, 3), num(d, 4));
    jv_free(key);
    jv_free(d);
  }
  printf("};\n");

  jv_free(symbols);
  jv_free(symbol_index);
  jv_free(constants);
  jv_free(constant_index);
  jv_free(defs_out);
  jv_free(deps_out);
  return 0;
}
