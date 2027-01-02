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
static void run_jq_input_meta_tests(void);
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
  run_jq_input_meta_tests();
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


static void jv_test(void) {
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

struct input_meta_test_data {
  jv filename;
  jv line;
  int calls;
};

static jv input_meta_test_filename(jq_state *jq, void *data) {
  return jv_copy(((struct input_meta_test_data *)data)->filename);
}

static jv input_meta_test_line(jq_state *jq, void *data) {
  return jv_copy(((struct input_meta_test_data *)data)->line);
}

static jv input_meta_test_input(jq_state *jq, void *data) {
  struct input_meta_test_data *source = data;
  if (++source->calls > 2)
    return jv_invalid();
  jv_free(source->filename);
  source->filename = jv_string(source->calls == 1 ? "first.log" : "second.log");
  jv_free(source->line);
  source->line = jv_number(source->calls * 10);
  return jv_number(source->calls);
}

static jv input_meta_test_error(jq_state *jq, void *data) {
  ((struct input_meta_test_data *)data)->calls++;
  return jv_invalid_with_msg(jv_string("read failed"));
}

static void input_meta_test_check(jq_state *jq, const char *program,
                                 const char *expected) {
  compile_args_and_check(jq, program, jv_object(), jv_null(), jv_parse(expected));
}

static void run_jq_input_meta_tests(void) {
  printf("Test input metadata callbacks\n");
  jq_state *jq = jq_init();
  assert(jq);
  struct input_meta_test_data first = {jv_string("memory.log"), jv_number(42), 0};
  struct input_meta_test_data second = {jv_string("other.log"), jv_number(99), 0};
  jq_input_meta_cb filename_cb, line_cb;
  void *data;
  jq_get_input_meta_cb(jq, &filename_cb, &line_cb, &data);
  assert(filename_cb == NULL && line_cb == NULL && data == NULL);

  // No callbacks, and a custom value callback without metadata, keep the
  // historical null filename and line-number error.
  const char *query = "[input_filename, (try input_line_number catch .)]";
  const char *unknown = "[null,\"Unknown input line number\"]";
  input_meta_test_check(jq, query, unknown);
  jq_set_input_cb(jq, input_meta_test_input, &first);
  input_meta_test_check(jq,
    "input | [input_filename, (try input_line_number catch .)]", unknown);
  assert(first.calls == 1);

  first.calls = 0;
  jq_set_input_meta_cb(jq, input_meta_test_filename, input_meta_test_line, &first);
  jq_get_input_meta_cb(jq, &filename_cb, &line_cb, &data);
  assert(filename_cb == input_meta_test_filename);
  assert(line_cb == input_meta_test_line && data == &first);
  input_meta_test_check(jq,
    "[inputs | [., input_filename, input_line_number, input_filename, input_line_number]]",
    "[[1,\"first.log\",10,\"first.log\",10],"
     "[2,\"second.log\",20,\"second.log\",20]]");
  assert(first.calls == 3); // Two inputs and EOF; metadata never reads input.
  input_meta_test_check(jq, query, "[\"second.log\",20]");
  assert(first.calls == 3);
  input_meta_test_check(jq, "[inputs]", "[]");
  assert(first.calls == 4);
  input_meta_test_check(jq, query, "[\"second.log\",20]");

  // Each missing callback falls back independently, including for jq_util.
  jq_set_input_meta_cb(jq, input_meta_test_filename, NULL, &first);
  input_meta_test_check(jq, query, "[\"second.log\",\"Unknown input line number\"]");
  jq_set_input_meta_cb(jq, NULL, input_meta_test_line, &first);
  input_meta_test_check(jq, query, "[null,20]");
  jq_util_input_state *util = jq_util_input_init(NULL, NULL);
  jq_set_input_cb(jq, jq_util_input_next_input_cb, util);
  input_meta_test_check(jq, query, "[null,20]");
  jq_set_input_meta_cb(jq, input_meta_test_filename, NULL, &first);
  input_meta_test_check(jq, query, "[\"second.log\",0]");
  jq_set_input_meta_cb(jq, NULL, NULL, NULL);
  input_meta_test_check(jq, query, "[null,0]");
  jq_set_input_cb(jq, NULL, NULL);
  jq_util_input_free(&util);

  // Direct jq_start, replacement userdata, recompilation, and repeated starts
  // retain the registration. The value and metadata callbacks can use
  // different userdata, and changing the value callback does not reset it.
  jq_set_input_meta_cb(jq, input_meta_test_filename, input_meta_test_line, &second);
  input_meta_test_check(jq, query, "[\"other.log\",99]");
  for (int i = 0; i < 2; i++) {
    jq_start(jq, jv_number(i), 0);
    assert(jv_equal(jq_next(jq), jv_parse("[\"other.log\",99]")));
    jv end = jq_next(jq);
    assert(!jv_is_valid(end) && !jv_invalid_has_msg(jv_copy(end)));
    jv_free(end);
  }
  jq_set_input_cb(jq, input_meta_test_error, &first);
  input_meta_test_check(jq, "try input catch .", "\"read failed\"");
  assert(first.calls == 5 && second.calls == 0);
  input_meta_test_check(jq, query, "[\"other.log\",99]");

  // Invalid filename values become null, while line errors retain their
  // messages; a missing line without a message gets the usual unknown error.
  jq_set_input_meta_cb(jq, input_meta_test_filename, input_meta_test_line, &first);
  jv_free(first.filename);
  first.filename = jv_invalid();
  jv_free(first.line);
  first.line = jv_invalid();
  input_meta_test_check(jq, query, unknown);
  jv_free(first.filename);
  first.filename = jv_invalid_with_msg(jv_string("filename unavailable"));
  jv_free(first.line);
  first.line = jv_invalid_with_msg(jv_string("line unavailable"));
  input_meta_test_check(jq, query, "[null,\"line unavailable\"]");

  // Wrong valid types are errors from the opt-in callback path only. Use
  // allocated objects/strings as well as null to exercise returned ownership.
  jv_free(first.filename);
  first.filename = jv_object_set(jv_object(), jv_string("unexpected"), jv_string("value"));
  jv_free(first.line);
  first.line = jv_string("42");
  const char *type_query = "[(try input_filename catch .), (try input_line_number catch .)]";
  const char *type_errors =
    "[\"input_filename callback must return a string or an invalid value\","
     "\"input_line_number callback must return a number or an invalid value\"]";
  input_meta_test_check(jq, type_query, type_errors);
  jv_free(first.filename);
  first.filename = jv_null();
  jv_free(first.line);
  first.line = jv_null();
  input_meta_test_check(jq, type_query, type_errors);
  jq_set_input_meta_cb(jq, NULL, NULL, NULL);
  jq_get_input_meta_cb(jq, &filename_cb, &line_cb, &data);
  assert(filename_cb == NULL && line_cb == NULL && data == NULL);
  input_meta_test_check(jq, query, unknown);
  jq_teardown(&jq);
  jv_free(first.filename);
  jv_free(first.line);

  // Interleave two instances and keep their cached strings alive after each
  // teardown. This catches global state and incorrect transfer of ownership.
  for (int i = 0; i < 8; i++) {
    jq = jq_init();
    jq_state *other = jq_init();
    assert(jq && other);
    struct input_meta_test_data local = {jv_string("local.log"), jv_number(i), 0};
    jq_set_input_meta_cb(jq, input_meta_test_filename, input_meta_test_line, &local);
    jq_set_input_meta_cb(other, input_meta_test_filename, input_meta_test_line, &second);
    int compiled = jq_compile(jq, "[input_filename,input_line_number], input_filename");
    assert(compiled);
    compiled = jq_compile(other, "[input_filename,input_line_number], input_filename");
    assert(compiled);
    jq_start(jq, jv_null(), 0);
    jq_start(other, jv_null(), 0);
    assert(jv_equal(jq_next(jq), JV_ARRAY(jv_string("local.log"), jv_number(i))));
    assert(jv_equal(jq_next(other), jv_parse("[\"other.log\",99]")));
    assert(jv_equal(jq_next(jq), jv_string("local.log")));
    assert(jv_equal(jq_next(other), jv_string("other.log")));
    jq_teardown(&jq);
    jq_teardown(&other);
    assert(jv_equal(jv_copy(local.filename), jv_string("local.log")));
    assert(jv_equal(jv_copy(second.filename), jv_string("other.log")));
    jv_free(local.filename);
    jv_free(local.line);
  }
  jv_free(second.filename);
  jv_free(second.line);
}
