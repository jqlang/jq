# Include this alongside each configured Makefile to use its test list and settings.
.PHONY: check-subdirs compile-check-local run-check-local
compile-check-local run-check-local: check-subdirs

check-subdirs:
	@set -e; for dir in $(SUBDIRS); do \
	  test "$$dir" = . || (cd "$$dir" && $(MAKE) $(AM_MAKEFLAGS) \
	    -f Makefile -f "$(check_rules)" abs_builddir="$$(pwd)" $(check_phase)-local); \
	done

compile-check-local: $(check_PROGRAMS) $(check_DATA)

# Automake 1.11 runs tests directly. Newer harnesses provide a test driver.
run-check-local:
	@set -e; result=0; srcdir="$(srcdir)"; export srcdir; \
	if test -n "$(DISABLE_HARD_ERRORS)"; then hard_errors=no; else hard_errors=yes; fi; \
	for name in $(TESTS); do \
	  program=./$$name; \
	  case " $(check_PROGRAMS) " in \
	    *" $$name "*) ;; \
	    *) test -f "$$program" || program="$$srcdir/$$name";; \
	  esac; \
	  if test ! -f "$$program"; then \
	    echo "Missing test $$name. Run make compile-check on the build machine." >&2; result=1; \
	  fi; \
	  log=$${name%$(EXEEXT)}; \
	  case $$log in */*) $(MKDIR_P) "$${log%/*}";; esac; \
	  case " $(XFAIL_TESTS) " in *" $$name "*) xfail=yes;; *) xfail=no;; esac; \
	  if test -n "$(LOG_DRIVER)"; then \
	    : > "$$log.trs"; \
	    $(AM_TESTS_ENVIRONMENT) $(TESTS_ENVIRONMENT) $(LOG_DRIVER) \
	      --test-name "$$name" --log-file "$$log.log" --trs-file "$$log.trs" \
	      --expect-failure "$$xfail" --enable-hard-errors "$$hard_errors" \
	      $(AM_LOG_DRIVER_FLAGS) $(LOG_DRIVER_FLAGS) \
	      -- $(LOG_COMPILE) "$$program" $(AM_TESTS_FD_REDIRECT); \
	    verdict=$$(sed -n 's/^:global-test-result: //p' "$$log.trs"); \
	  else \
	    status=0; $(AM_TESTS_ENVIRONMENT) $(TESTS_ENVIRONMENT) \
	      $(LOG_COMPILER) $(AM_LOG_FLAGS) $(LOG_FLAGS) "$$program" > "$$log.log" 2>&1 || status=$$?; \
	    case $$status:$$xfail:$$hard_errors in \
	      0:no:*) verdict=PASS;; 0:yes:*) verdict=XPASS;; 77:*) verdict=SKIP;; \
	      99:*:yes) verdict=FAIL;; *:yes:*) verdict=XFAIL;; *) verdict=FAIL;; \
	    esac; \
	    echo "$$verdict: $$name"; \
	  fi; \
	  case $$verdict in PASS|SKIP|XFAIL) ;; \
	    *) result=1; test -z "$(VERBOSE)" || cat "$$log.log";; \
	  esac; \
	done; exit $$result
