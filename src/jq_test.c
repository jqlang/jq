#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <stdlib.h>
#ifdef HAVE_PTHREAD
#include <pthread.h>
#endif
#include "jv.h"
#include "jq.h"

static void jv_test(void);
static void run_jq_tests(jv, int, FILE *, int, int);
static void run_jq_start_state_tests(void);
static void run_jq_compile_args_tests(void);
static void run_jq_recompile_tests(void);
static void run_jq_exhaust_and_reuse_tests(void);
static void run_jq_error_cb_tests(void);
#ifdef HAVE_PTHREAD
static void run_jq_pthread_tests(void);
#endif

int jq_testsuite(jv libdirs, int verbose, int argc, char* argv[]) {
  int skip = -1;
  int take = -1;
  int nfiles = 0;
  jv_test();
  for (int i = 0; i < argc; i++) {
    if (!strcmp(argv[i], "--skip")) {
      if (++i >= argc) {
        fprintf(stderr, "--skip requires an argument\n");
        exit(1);
      }
      skip = atoi(argv[i]);
    } else if (!strcmp(argv[i], "--take")) {
      if (++i >= argc) {
        fprintf(stderr, "--take requires an argument\n");
        exit(1);
      }
      take = atoi(argv[i]);
    } else {
      FILE *testdata = fopen(argv[i], "r");
      if (!testdata) {
        perror("fopen");
        exit(1);
      }
      run_jq_tests(jv_copy(libdirs), verbose, testdata, skip, take);
      fclose(testdata);
      nfiles++;
    }
  }
  if (nfiles == 0)
    run_jq_tests(jv_copy(libdirs), verbose, stdin, skip, take);
  jv_free(libdirs);
  run_jq_start_state_tests();
  run_jq_compile_args_tests();
  run_jq_recompile_tests();
  run_jq_exhaust_and_reuse_tests();
  run_jq_error_cb_tests();
#ifdef HAVE_PTHREAD
  run_jq_pthread_tests();
#endif
  return 0;
}

static int skipline(const char* buf) {
  int p = 0;
  while (buf[p] == ' ' || buf[p] == '\t') p++;
  if (buf[p] == '#' || buf[p] == '\n' || buf[p] == 0) return 1;
  return 0;
}

static int checkerrormsg(const char* buf) {
  return strcmp(buf, "%%FAIL\n") == 0;
}

static int checkfail(const char* buf) {
  return strcmp(buf, "%%FAIL\n") == 0 || strcmp(buf, "%%FAIL IGNORE MSG\n") == 0;
}

struct err_data {
  char buf[4096];
};

static void test_err_cb(void *data, jv e) {
  struct err_data *err_data = data;
  if (jv_get_kind(e) != JV_KIND_STRING)
    e = jv_dump_string(e, JV_PRINT_INVALID);
  if (!strncmp(jv_string_value(e), "jq: error", sizeof("jq: error") - 1))
    snprintf(err_data->buf, sizeof(err_data->buf), "%s", jv_string_value(e));
  jv_free(e);
}

static void run_jq_tests(jv lib_dirs, int verbose, FILE *testdata, int skip, int take) {
  char prog[4096] = {0};
  char buf[4096];
  struct err_data err_msg;
  int tests = 0, passed = 0, invalid = 0;
  unsigned int lineno = 0;
  int must_fail = 0;
  int check_msg = 0;
  jq_state *jq = NULL;

  int tests_to_skip = skip > 0 ? skip : 0;
  int tests_to_take = take;

  jq = jq_init();
  assert(jq);
  if (jv_get_kind(lib_dirs) == JV_KIND_NULL)
    lib_dirs = jv_array();
  jq_set_attr(jq, jv_string("JQ_LIBRARY_PATH"), lib_dirs);

  while (1) {
    if (!fgets(prog, sizeof(prog), testdata)) break;
    lineno++;
    if (skipline(prog)) continue;
    if (checkfail(prog)) {
      must_fail = 1;
      check_msg = checkerrormsg(prog);
      jq_set_error_cb(jq, test_err_cb, &err_msg);
      continue;
    }
    if (prog[strlen(prog)-1] == '\n') prog[strlen(prog)-1] = 0;

    if (skip > 0) {
      skip--;
      goto next;
    } else if (skip == 0) {
      printf("Skipped %d tests\n", tests_to_skip);
      skip = -1;
    }

    if (take > 0) {
      take--;
    } else if (take == 0) {
      printf("Hit the number of tests limit (%d), breaking\n", tests_to_take);
      break;
    }

    int pass = 1;
    tests++;
    printf("Test #%d: '%s' at line number %u\n", tests + tests_to_skip, prog, lineno);
    int compiled = jq_compile(jq, prog);

    if (must_fail) {
      jq_set_error_cb(jq, NULL, NULL);
      if (compiled) {
        printf("*** Test program compiled successfully, but should fail at line number %u: %s\n", lineno, prog);
        goto fail;
      }
      char *err_buf = err_msg.buf;
      while (fgets(buf, sizeof(buf), testdata)) {
        lineno++;
        if (skipline(buf)) break;
        if (check_msg) {
          if (buf[strlen(buf)-1] == '\n') buf[strlen(buf)-1] = '\0';
          if (strncmp(buf, err_buf, strlen(buf)) != 0) {
            if (strchr(err_buf, '\n')) *strchr(err_buf, '\n') = '\0';
            printf("*** Erroneous program failed with '%s', but expected '%s' at line number %u: %s\n", err_buf, buf, lineno, prog);
            goto fail;
          }
          err_buf += strlen(buf);
          if (*err_buf == '\n') err_buf++;
        }
      }
      if (check_msg && *err_buf != '\0') {
        if (strchr(err_buf, '\n')) *strchr(err_buf, '\n') = '\0';
        printf("*** Erroneous program failed with extra message '%s' at line %u: %s\n", err_buf, lineno, prog);
        invalid++;
        pass = 0;
      }
      must_fail = 0;
      check_msg = 0;
      passed += pass;
      continue;
    }

    if (!compiled) {
      printf("*** Test program failed to compile at line %u: %s\n", lineno, prog);
      goto fail;
    }
    if (verbose) {
      printf("Disassembly:\n");
      jq_dump_disassembly(jq, 2);
      printf("\n");
    }
    if (!fgets(buf, sizeof(buf), testdata)) { invalid++; break; }
    lineno++;
    jv input = jv_parse(buf);
    if (!jv_is_valid(input)) {
      printf("*** Input is invalid on line %u: %s\n", lineno, buf);
      goto fail;
    }
    jq_start(jq, input, verbose ? JQ_DEBUG_TRACE : 0);

    while (fgets(buf, sizeof(buf), testdata)) {
      lineno++;
      if (skipline(buf)) break;
      jv expected = jv_parse(buf);
      if (!jv_is_valid(expected)) {
        printf("*** Expected result is invalid on line %u: %s\n", lineno, buf);
        goto fail;
      }
      jv actual = jq_next(jq);
      if (!jv_is_valid(actual)) {
        jv_free(expected);
        jv_free(actual);
        printf("*** Insufficient results for test at line number %u: %s\n", lineno, prog);
        pass = 0;
        break;
      } else if (!jv_equal(jv_copy(expected), jv_copy(actual))) {
        printf("*** Expected ");
        jv_dump(jv_copy(expected), 0);
        printf(", but got ");
        jv_dump(jv_copy(actual), 0);
        printf(" for test at line number %u: %s\n", lineno, prog);
        pass = 0;
      }
#ifdef USE_DECNUM
      jv as_string = jv_dump_string(jv_copy(expected), 0);
      jv reparsed = jv_parse_sized(jv_string_value(as_string), jv_string_length_bytes(jv_copy(as_string)));
      if (!jv_equal(jv_copy(expected), jv_copy(reparsed))) {
        printf("*** Expected result should be equal after reparsing, but got ");
        jv_dump(jv_copy(reparsed), 0);
        printf(" for test at line %u: %s\n", lineno, buf);
        pass = 0;
      }
      jv_free(as_string);
      jv_free(reparsed);
#endif
      jv_free(expected);
      jv_free(actual);
    }
    if (pass) {
      jv extra = jq_next(jq);
      if (jv_is_valid(extra)) {
        printf("*** Superfluous result: ");
        jv_dump(extra, 0);
        printf(" for test at line number %u, %s\n", lineno, prog);
        invalid++;
        pass = 0;
      } else if (jv_invalid_has_msg(jv_copy(extra))) {
        printf("*** Unexpected runtime error: ");
        jv_dump(jv_invalid_get_msg(extra), 0);
        printf(" for test: %s\n", prog);
        pass = 0;
      } else {
        jv_free(extra);
      }
    }
    passed += pass;
    continue;

fail:
    invalid++;

next:
    while (fgets(buf, sizeof(buf), testdata)) {
      lineno++;
      if (skipline(buf)) break;
    }
    must_fail = 0;
    check_msg = 0;
  }
  jq_teardown(&jq);

  int total_skipped = tests_to_skip;

  if (skip > 0) {
    total_skipped = tests_to_skip - skip;
  }

  printf("%d of %d tests passed (%d malformed, %d skipped)\n",
    passed, tests, invalid, total_skipped);

  if (skip > 0) {
    printf("WARN: skipped past the end of file, exiting with status 2\n");
    exit(2);
  }

  if (passed != tests) exit(1);
}


static int test_start_state(jq_state *jq, char *prog) {
  int pass = 1;
  jv message = jq_get_error_message(jq);
  if (jv_is_valid(message)) {
    printf("*** Expected error_message to be invalid after jq_start: %s\n", prog);
    pass = 0;
  }
  jv_free(message);

  jv exit_code = jq_get_exit_code(jq);
  if (jv_is_valid(exit_code)) {
    printf("*** Expected exit_code to be invalid after jq_start: %s\n", prog);
    pass = 0;
  }
  jv_free(exit_code);

  if (jq_halted(jq)) {
    printf("*** Expected jq to not be halted after jq_start: %s\n", prog);
    pass = 0;
  }

  return pass;
}

// Test jq_state is reset after subsequent calls to jq_start.
static void test_jq_start_resets_state(char *prog, const char *input) {
  printf("Test jq_state: %s\n", prog);
  jq_state *jq = jq_init();
  assert(jq);

  int compiled = jq_compile(jq, prog);
  assert(compiled);

  // First call to jq_start. Run until completion.
  jv parsed_input = jv_parse(input);
  assert(jv_is_valid(parsed_input));
  jq_start(jq, parsed_input, 0);
  assert(test_start_state(jq, prog));
  while (1) {
    jv result = jq_next(jq);
    int valid = jv_is_valid(result);
    jv_free(result);
    if (!valid) { break; }
  }

  // Second call to jq_start.
  jv parsed_input2 = jv_parse(input);
  assert(jv_is_valid(parsed_input2));
  jq_start(jq, parsed_input2, 0);
  assert(test_start_state(jq, prog));

  jq_teardown(&jq);
}

static void run_jq_start_state_tests(void) {
  test_jq_start_resets_state(".[]", "[1,2,3]");
  test_jq_start_resets_state(".[] | if .%2 == 0 then halt_error else . end", "[1,2,3]");
}

static void compile_args_and_check(jq_state *jq, const char *prog,
                                   jv args, jv input, jv expected) {
  printf("  subtest: %s\n", prog);
  int compiled = jq_compile_args(jq, prog, args);
  assert(compiled);

  jq_start(jq, input, 0);
  jv result = jq_next(jq);
  assert(jv_is_valid(result));
  assert(jv_equal(result, expected));

  jv extra = jq_next(jq);
  assert(!jv_is_valid(extra));
  jv_free(extra);
}

// Test that jq_compile_args() with array arguments handles jv
// refcounting correctly in args2obj(). The array path converts
// [{"name":"k","value":"v"}, ...] into {"k":"v", ...}.
static void run_jq_compile_args_tests(void) {
  printf("Test jq_compile_args with array args\n");
  jq_state *jq = jq_init();
  assert(jq);

  // Empty array: loop body never runs, kk/vk allocated and freed
  compile_args_and_check(jq, "42",
    jv_array(), jv_null(), jv_number(42));

  // Single element: one iteration, no reuse of kk/vk
  compile_args_and_check(jq, "$val",
    JV_ARRAY(JV_OBJECT(jv_string("name"), jv_string("val"),
                       jv_string("value"), jv_number(42))),
    jv_null(), jv_number(42));

  // Two elements: minimum to trigger former UAF on iteration 2
  compile_args_and_check(jq, "$x + $y",
    JV_ARRAY(JV_OBJECT(jv_string("name"), jv_string("x"),
                       jv_string("value"), jv_number(1)),
             JV_OBJECT(jv_string("name"), jv_string("y"),
                       jv_string("value"), jv_number(2))),
    jv_null(), jv_number(3));

  // Three elements: exercises further loop iterations
  compile_args_and_check(jq, "$a + $b + $c",
    JV_ARRAY(JV_OBJECT(jv_string("name"), jv_string("a"),
                       jv_string("value"), jv_string("hello")),
             JV_OBJECT(jv_string("name"), jv_string("b"),
                       jv_string("value"), jv_string(" ")),
             JV_OBJECT(jv_string("name"), jv_string("c"),
                       jv_string("value"), jv_string("world"))),
    jv_null(), jv_string("hello world"));

  // Object args: bypasses args2obj loop via early return
  compile_args_and_check(jq, "$x * $y",
    JV_OBJECT(jv_string("x"), jv_number(10),
              jv_string("y"), jv_number(20)),
    jv_null(), jv_number(200));

  jq_teardown(&jq);
}


// Test that recompiling on the same jq_state doesn't leak or
// double-free the previous bytecode, and that switching between
// jq_compile and jq_compile_args works correctly.
static void run_jq_recompile_tests(void) {
  printf("Test jq recompile on same state\n");
  jq_state *jq = jq_init();
  assert(jq);

  // First program via jq_compile
  int compiled = jq_compile(jq, ". + 1");
  assert(compiled);
  jq_start(jq, jv_number(1), 0);
  jv r = jq_next(jq);
  assert(jv_is_valid(r));
  assert(jv_number_value(r) == 2);
  jv_free(r);
  r = jq_next(jq);
  assert(!jv_is_valid(r));
  jv_free(r);

  // Recompile with a different program on the same state
  compiled = jq_compile(jq, ". * 2");
  assert(compiled);
  jq_start(jq, jv_number(5), 0);
  r = jq_next(jq);
  assert(jv_is_valid(r));
  assert(jv_number_value(r) == 10);
  jv_free(r);
  r = jq_next(jq);
  assert(!jv_is_valid(r));
  jv_free(r);

  // Recompile via jq_compile_args with array args (args2obj path)
  compiled = jq_compile_args(jq, "$n + $m",
    JV_ARRAY(JV_OBJECT(jv_string("name"), jv_string("n"),
                       jv_string("value"), jv_number(100)),
             JV_OBJECT(jv_string("name"), jv_string("m"),
                       jv_string("value"), jv_number(7))));
  assert(compiled);
  jq_start(jq, jv_null(), 0);
  r = jq_next(jq);
  assert(jv_is_valid(r));
  assert(jv_number_value(r) == 107);
  jv_free(r);
  r = jq_next(jq);
  assert(!jv_is_valid(r));
  jv_free(r);

  // Back to jq_compile after jq_compile_args
  compiled = jq_compile(jq, ". - 1");
  assert(compiled);
  jq_start(jq, jv_number(10), 0);
  r = jq_next(jq);
  assert(jv_is_valid(r));
  assert(jv_number_value(r) == 9);
  jv_free(r);
  r = jq_next(jq);
  assert(!jv_is_valid(r));
  jv_free(r);

  jq_teardown(&jq);
}


// Test that exhausting jq_next doesn't corrupt state, and that
// the same jq_state can be reused with jq_start after exhaustion.
static void run_jq_exhaust_and_reuse_tests(void) {
  printf("Test jq exhaust and reuse\n");
  jq_state *jq = jq_init();
  assert(jq);

  int compiled = jq_compile(jq, ".[]");
  assert(compiled);

  // First run: drain all results
  jq_start(jq, jv_parse("[1,2,3]"), 0);
  for (int i = 1; i <= 3; i++) {
    jv r = jq_next(jq);
    assert(jv_is_valid(r));
    assert(jv_number_value(r) == i);
    jv_free(r);
  }
  jv r = jq_next(jq);
  assert(!jv_is_valid(r));
  jv_free(r);

  // Reuse with new input on the same compiled program
  jq_start(jq, jv_parse("[10,20]"), 0);
  r = jq_next(jq);
  assert(jv_is_valid(r));
  assert(jv_number_value(r) == 10);
  jv_free(r);
  r = jq_next(jq);
  assert(jv_is_valid(r));
  assert(jv_number_value(r) == 20);
  jv_free(r);
  r = jq_next(jq);
  assert(!jv_is_valid(r));
  jv_free(r);

  // Reuse again with empty array (zero results)
  jq_start(jq, jv_parse("[]"), 0);
  r = jq_next(jq);
  assert(!jv_is_valid(r));
  jv_free(r);

  // Reuse once more after zero-result run
  jq_start(jq, jv_parse("[99]"), 0);
  r = jq_next(jq);
  assert(jv_is_valid(r));
  assert(jv_number_value(r) == 99);
  jv_free(r);
  r = jq_next(jq);
  assert(!jv_is_valid(r));
  jv_free(r);

  jq_teardown(&jq);
}


static void run_jq_error_cb_tests(void) {
  printf("Test jq default error callback\n");
  fflush(stdout);
  jq_state *jq = jq_init();
  assert(jq);
  jq_report_error(jq, jv_invalid_with_msg(jv_null()));
  jq_teardown(&jq);
}


/// pthread regression test
#ifdef HAVE_PTHREAD
#define NUMBER_OF_THREADS 3
struct test_pthread_data {
    int result;
};

static int test_pthread_jq_parse(jq_state *jq, struct jv_parser *parser)
{
    int rv = 0;
    jv value;

    value = jv_parser_next(parser);
    while (jv_is_valid(value)) {
        jq_start(jq, value, 0);
        jv result = jq_next(jq);

        while (jv_is_valid(result)) {
            jv_free(result);
            result = jq_next(jq);
        }
        jv_free(result);
        value = jv_parser_next(parser);
    }
    jv_free(value);
    return rv;
}

static void *test_pthread_run(void *ptr) {
    int rv;
    jq_state *jq;
    const char *prg = ".data";
    const char *buf = "{ \"data\": 1 }";
    struct test_pthread_data *data = ptr;

    jq = jq_init();
    if (jq_compile(jq, prg) == 0) {
        jq_teardown(&jq);
        return NULL;
    }

    struct jv_parser *parser = jv_parser_new(0);
    jv_parser_set_buf(parser, buf, strlen(buf), 0);
    rv = test_pthread_jq_parse(jq, parser);

    data->result = rv;

    jv_parser_free(parser);
    jq_teardown(&jq);
    return NULL;
}

static void run_jq_pthread_tests(void) {
    pthread_t threads[NUMBER_OF_THREADS];
    struct test_pthread_data data[NUMBER_OF_THREADS];
    int createerror;
    int a;

    memset(&threads, 0, sizeof(threads));
    memset(&data, 0, sizeof(data));

    // Create all threads
    for (a = 0; a < NUMBER_OF_THREADS; ++a) {
        createerror = pthread_create(&threads[a], NULL, test_pthread_run, &data[a]);
        assert(createerror == 0);
    }

    // wait for all threads
    for(a = 0; a < NUMBER_OF_THREADS; ++a) {
#ifdef __MVS__
        if (threads[a].__ != 0) {
#else
        if (threads[a] != 0) {
#endif
            pthread_join(threads[a], NULL);
        }
    }

    // check results
    for(a = 0; a < NUMBER_OF_THREADS; ++a) {
        assert(data[a].result == 0);
    }
}
#endif // HAVE_PTHREAD


static void test_parser_string_spans(void) {
  struct jv_parser *parser = jv_parser_new(0);
  char first[513];
  first[0] = '"';
  memset(first + 1, 'a', sizeof(first) - 1);
  jv_parser_set_buf(parser, first, sizeof(first), 1);
  jv value = jv_parser_next(parser);
  assert(!jv_is_valid(value));
  assert(!jv_invalid_has_msg(jv_copy(value)));
  assert(jv_parser_remaining(parser) == 0);
  jv_free(value);

  char second[43];
  second[0] = '\\';
  second[1] = '"';
  memset(second + 2, 'b', 40);
  second[42] = '"';
  jv_parser_set_buf(parser, second, sizeof(second), 0);
  value = jv_parser_next(parser);
  assert(jv_get_kind(value) == JV_KIND_STRING);
  assert(jv_string_length_bytes(jv_copy(value)) == 553);
  const char *text = jv_string_value(value);
  assert(memcmp(text, first + 1, sizeof(first) - 1) == 0);
  assert(text[512] == '"');
  for (int i = 513; i < 553; i++)
    assert(text[i] == 'b');
  jv_free(value);
  jv_parser_free(parser);

  // A large token leaves a large token buffer for subsequent short strings.
  parser = jv_parser_new(0);
  const int run_lengths[] = {15, 16, 17, 24, 31, 32, 33, 63, 64};
  char runs[512 + 3 +
            (sizeof(run_lengths) / sizeof(run_lengths[0])) * (64 + 3)];
  char *end = runs;
  *end++ = '"';
  memset(end, 'a', 512);
  end += 512;
  *end++ = '"';
  *end++ = '\n';
  for (int i = 0; i < (int)(sizeof(run_lengths) / sizeof(run_lengths[0])); i++) {
    *end++ = '"';
    memset(end, 'b', run_lengths[i]);
    end += run_lengths[i];
    *end++ = '"';
    *end++ = '\n';
  }
  jv_parser_set_buf(parser, runs, end - runs, 0);
  value = jv_parser_next(parser);
  assert(jv_get_kind(value) == JV_KIND_STRING);
  assert(jv_string_length_bytes(jv_copy(value)) == 512);
  jv_free(value);
  for (int i = 0; i < (int)(sizeof(run_lengths) / sizeof(run_lengths[0])); i++) {
    value = jv_parser_next(parser);
    assert(jv_get_kind(value) == JV_KIND_STRING);
    assert(jv_string_length_bytes(jv_copy(value)) == run_lengths[i]);
    text = jv_string_value(value);
    for (int j = 0; j < run_lengths[i]; j++)
      assert(text[j] == 'b');
    jv_free(value);
  }
  value = jv_parser_next(parser);
  assert(!jv_is_valid(value));
  assert(!jv_invalid_has_msg(jv_copy(value)));
  jv_free(value);
  jv_parser_free(parser);

  // Escapes after both short and long ordinary runs.
  const int escape_runs[] = {24, 64};
  for (int r = 0; r < (int)(sizeof(escape_runs) / sizeof(escape_runs[0])); r++) {
    int run = escape_runs[r];
    char escapes[2 + 20 * (64 + 2)];
    end = escapes;
    *end++ = '"';
    for (int i = 0; i < 20; i++) {
      memset(end, 'a', run);
      end += run;
      *end++ = '\\';
      *end++ = 'n';
    }
    *end++ = '"';
    parser = jv_parser_new(0);
    jv_parser_set_buf(parser, escapes, end - escapes, 0);
    value = jv_parser_next(parser);
    assert(jv_get_kind(value) == JV_KIND_STRING);
    assert(jv_string_length_bytes(jv_copy(value)) == 20 * (run + 1));
    text = jv_string_value(value);
    for (int i = 0; i < 20; i++) {
      assert(memcmp(text + i * (run + 1), escapes + 1 + i * (run + 2), run) == 0);
      assert(text[i * (run + 1) + run] == '\n');
    }
    jv_free(value);
    jv_parser_free(parser);
  }

  parser = jv_parser_new(0);
  char invalid[36];
  invalid[0] = '"';
  memset(invalid + 1, 'a', 32);
  invalid[33] = '\n';
  invalid[34] = 'b';
  invalid[35] = '"';
  jv_parser_set_buf(parser, invalid, sizeof(invalid), 0);
  value = jv_parser_next(parser);
  assert(jv_invalid_has_msg(jv_copy(value)));
  jv error = jv_invalid_get_msg(value);
  assert(strstr(jv_string_value(error), "line 2, column 2") != NULL);
  jv_free(error);
  jv_parser_free(parser);

  // A raw newline in a copied span must still advance the error location.
  parser = jv_parser_new(0);
  char invalid_span[83];
  invalid_span[0] = '"';
  memset(invalid_span + 1, 'a', 48);
  invalid_span[49] = '\n';
  memset(invalid_span + 50, 'b', 32);
  invalid_span[82] = '"';
  jv_parser_set_buf(parser, invalid_span, sizeof(invalid_span), 0);
  value = jv_parser_next(parser);
  assert(jv_invalid_has_msg(jv_copy(value)));
  error = jv_invalid_get_msg(value);
  assert(strstr(jv_string_value(error), "line 2, column 33") != NULL);
  jv_free(error);
  jv_parser_free(parser);

  parser = jv_parser_new(JV_PARSE_SEQ);
  char sequence[69];
  sequence[0] = '\036';
  sequence[1] = '"';
  memset(sequence + 2, 'a', 64);
  sequence[66] = '\036';
  sequence[67] = '1';
  sequence[68] = '\n';
  jv_parser_set_buf(parser, sequence, sizeof(sequence), 0);
  value = jv_parser_next(parser);
  assert(jv_invalid_has_msg(jv_copy(value)));
  error = jv_invalid_get_msg(value);
  assert(strstr(jv_string_value(error), "Truncated value") != NULL);
  jv_free(error);
  value = jv_parser_next(parser);
  assert(jv_get_kind(value) == JV_KIND_NUMBER);
  assert(jv_number_value(value) == 1);
  jv_free(value);
  jv_parser_free(parser);
}

static void jv_test(void) {
  test_parser_string_spans();
  /// JSON parser regression tests
  {
    jv v = jv_parse("{\"a':\"12\"}");
    assert(jv_get_kind(v) == JV_KIND_INVALID);
    v = jv_invalid_get_msg(v);
    assert(strcmp(jv_string_value(v), "Expected separator between values at line 1, column 9 (while parsing '{\"a':\"12\"}')") == 0);
    jv_free(v);
  }
  {
    struct jv_parser *parser = jv_parser_new(JV_PARSE_STREAM_ERRORS);
    const char *input = "invalid";
    jv_parser_set_buf(parser, input, strlen(input), 0);
    jv v = jv_parser_next(parser);
    assert(jv_get_kind(v) == JV_KIND_INVALID);
    assert(jv_invalid_has_msg(jv_copy(v)));
    jv_free(v);
    jv_parser_free(parser);
  }
  /// Arrays and numbers
  {
    jv a = jv_array();
    assert(jv_get_kind(a) == JV_KIND_ARRAY);
    assert(jv_array_length(jv_copy(a)) == 0);
    assert(jv_array_length(jv_copy(a)) == 0);

    a = jv_array_append(a, jv_number(42));
    assert(jv_array_length(jv_copy(a)) == 1);
    assert(jv_number_value(jv_array_get(jv_copy(a), 0)) == 42);

    jv a2 = jv_array_append(jv_array(), jv_number(42));
    assert(jv_equal(jv_copy(a), jv_copy(a)));
    assert(jv_equal(jv_copy(a2), jv_copy(a2)));
    assert(jv_equal(jv_copy(a), jv_copy(a2)));
    assert(jv_equal(jv_copy(a2), jv_copy(a)));
    jv_free(a2);

    a2 = jv_array_append(jv_array(), jv_number(19));
    assert(!jv_equal(jv_copy(a), jv_copy(a2)));
    assert(!jv_equal(jv_copy(a2), jv_copy(a)));
    jv_free(a2);


    assert(jv_get_refcnt(a) == 1);
    a = jv_array_append(a, jv_copy(a));
    assert(jv_get_refcnt(a) == 1);

    assert(jv_array_length(jv_copy(a)) == 2);
    assert(jv_number_value(jv_array_get(jv_copy(a), 0)) == 42);

    for (int i=0; i<10; i++) {
      jv subarray = jv_array_get(jv_copy(a), 1);
      assert(jv_get_kind(subarray) == JV_KIND_ARRAY);
      assert(jv_array_length(jv_copy(subarray)) == 1);
      assert(jv_number_value(jv_array_get(jv_copy(subarray), 0)) == 42);
      jv_free(subarray);
    }


    jv subarray = jv_array_get(jv_copy(a), 1);
    assert(jv_get_kind(subarray) == JV_KIND_ARRAY);
    assert(jv_array_length(jv_copy(subarray)) == 1);
    assert(jv_number_value(jv_array_get(jv_copy(subarray), 0)) == 42);

    jv sub2 = jv_copy(subarray);
    sub2 = jv_array_append(sub2, jv_number(19));

    assert(jv_get_kind(sub2) == JV_KIND_ARRAY);
    assert(jv_array_length(jv_copy(sub2)) == 2);
    assert(jv_number_value(jv_array_get(jv_copy(sub2), 0)) == 42);
    assert(jv_number_value(jv_array_get(jv_copy(sub2), 1)) == 19);

    assert(jv_get_kind(subarray) == JV_KIND_ARRAY);
    assert(jv_array_length(jv_copy(subarray)) == 1);
    assert(jv_number_value(jv_array_get(jv_copy(subarray), 0)) == 42);

    jv_free(subarray);

    void* before = sub2.u.ptr;
    sub2 = jv_array_append(sub2, jv_number(200));
    void* after = sub2.u.ptr;
    assert(before == after);
    jv_free(sub2);

    jv a3 = jv_array_append(jv_copy(a), jv_number(19));
    assert(jv_array_length(jv_copy(a3)) == 3);
    assert(jv_number_value(jv_array_get(jv_copy(a3), 0)) == 42);
    assert(jv_array_length(jv_array_get(jv_copy(a3), 1)) == 1);
    assert(jv_number_value(jv_array_get(jv_copy(a3), 2)) == 19);
    jv_free(a3);


    jv a4 = jv_array();
    a4 = jv_array_append(a4, jv_number(1));
    a4 = jv_array_append(a4, jv_number(2));
    jv a5 = jv_copy(a4);
    a4 = jv_array_append(a4, jv_number(3));
    a4 = jv_array_slice(a4, 0, 1);
    assert(jv_array_length(jv_copy(a4)) == 1);
    a4 = jv_array_append(a4, jv_number(4));
    assert(jv_array_length(jv_copy(a4)) == 2);
    assert(jv_array_length(jv_copy(a5)) == 2);
    jv_free(a4);
    jv_free(a5);


    assert(jv_array_length(jv_copy(a)) == 2);
    assert(jv_number_value(jv_array_get(jv_copy(a), 0)) == 42);
    assert(jv_array_length(jv_array_get(jv_copy(a), 1)) == 1);


    //jv_dump(jv_copy(a), 0); printf("\n");
    jv_free(a);
  }


  /// Strings
  {
    assert(jv_equal(jv_string("foo"), jv_string_sized("foo", 3)));
    char nasty[] = "foo\0";
    jv shortstr = jv_string(nasty), longstr = jv_string_sized(nasty, sizeof(nasty));
    assert(jv_string_length_bytes(jv_copy(shortstr)) == (int)strlen(nasty));
    assert(jv_string_length_bytes(jv_copy(longstr)) == (int)sizeof(nasty));
    jv_free(shortstr);
    jv_free(longstr);


    char a1s[] = "hello", a2s[] = "hello", bs[] = "goodbye";
    jv a1 = jv_string(a1s), a2 = jv_string(a2s), b = jv_string(bs);
    assert(jv_equal(jv_copy(a1), jv_copy(a2)));
    assert(jv_equal(jv_copy(a2), jv_copy(a1)));
    assert(!jv_equal(jv_copy(a1), jv_copy(b)));

    assert(jv_string_hash(jv_copy(a1)) == jv_string_hash(jv_copy(a1)));
    assert(jv_string_hash(jv_copy(a1)) == jv_string_hash(jv_copy(a2)));
    assert(jv_string_hash(jv_copy(b)) != jv_string_hash(jv_copy(a1)));
    jv_free(a1);
    jv_free(a2);
    jv_free(b);

    assert(jv_equal(jv_string("hello42!"), jv_string_fmt("hello%d%s", 42, "!")));
    char big[20000];
    for (int i=0; i<(int)sizeof(big); i++) big[i] = 'a';
    big[sizeof(big)-1] = 0;
    jv str = jv_string_fmt("%s", big);
    assert(jv_string_length_bytes(jv_copy(str)) == sizeof(big) - 1);
    assert(!strcmp(big, jv_string_value(str)));
    jv_free(str);

    jv codepoints = jv_array();
    codepoints = jv_array_append(codepoints, jv_number(-0.5));
    codepoints = jv_array_append(codepoints, jv_number(-1e100));
    codepoints = jv_array_append(codepoints, jv_number(1e100));
    codepoints = jv_array_append(codepoints, jv_number(INFINITY));
    codepoints = jv_array_append(codepoints, jv_number(-INFINITY));
    codepoints = jv_array_append(codepoints, jv_number(NAN));
    codepoints = jv_array_append(codepoints, jv_number(-0.0));
    codepoints = jv_array_append(codepoints, jv_number(0xD800));
    codepoints = jv_array_append(codepoints, jv_number(1114111.9));
    codepoints = jv_array_append(codepoints, jv_number(1114112.0));
    jv imploded = jv_string_implode(codepoints);
    jv exploded = jv_string_explode(imploded);
    jv expected = jv_parse("[65533,65533,65533,65533,65533,65533,0,65533,1114111,65533]");
    assert(jv_equal(exploded, expected));
  }

  /// Objects
  {
    jv o1 = jv_object();
    o1 = jv_object_set(o1, jv_string("foo"), jv_number(42));
    o1 = jv_object_set(o1, jv_string("bar"), jv_number(24));
    assert(jv_number_value(jv_object_get(jv_copy(o1), jv_string("foo"))) == 42);
    assert(jv_number_value(jv_object_get(jv_copy(o1), jv_string("bar"))) == 24);

    jv o2 = jv_object_set(jv_copy(o1), jv_string("foo"), jv_number(420));
    o2 = jv_object_set(o2, jv_string("bar"), jv_number(240));
    assert(jv_number_value(jv_object_get(jv_copy(o1), jv_string("foo"))) == 42);
    assert(jv_number_value(jv_object_get(jv_copy(o1), jv_string("bar"))) == 24);
    assert(jv_number_value(jv_object_get(jv_copy(o2), jv_string("foo"))) == 420);
    jv_free(o1);
    assert(jv_number_value(jv_object_get(jv_copy(o2), jv_string("bar"))) == 240);

    //jv_dump(jv_copy(o2), 0); printf("\n");
    jv_free(o2);
  }

  {
    jv msg = jv_string("boom");
    jv x = jv_dump_string(jv_invalid_with_msg(jv_copy(msg)), JV_PRINT_INVALID);
    assert(jv_equal(x, jv_string("<invalid:\"boom\">")));
    assert(jv_get_refcnt(msg) == 1);
    jv_free(msg);
  }
}
