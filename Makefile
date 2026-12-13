JSON_C_CFLAGS=$(shell pkg-config --cflags json-c)
JSON_C_LDFLAGS=$(shell pkg-config --libs json-c)
YYJSON_CFLAGS=$(shell pkg-config --cflags yyjson)
YYJSON_LDFLAGS=$(shell pkg-config --libs yyjson)

include config.mk

all: test-json-c-get-a test-json-update test-json-filter test-json-filter-exist test-json-subpath test-json-c-array-root test-json-filter-and-missing-key test-json-get-array-big-index test-json-union test-json-audit-bugs test-json-crash-vectors test-json-my-fuzz test-json-regex-overflow test-json-long-deep-keys test-json-repro-filter-walker

YYJSON_TESTS=test-yyjson

bench:
	make -C bench

bench-clean:
	make -C bench clean

.PHONY: all clean tests pip-dev pip-dev bench bench-clean tests-cli tests-rust cbd-tests cov

CFLAGS+= -Wall -Wextra -Wno-unused-function -Wno-unused-parameter -O0 -g

test-json-c-get-a: tests/json-c/get-a.c $(EXTRA_FILES) csonpath_json-c.h csonpath.h csonpath_do.h
	$(CC) tests/json-c/get-a.c  $(EXTRA_FILES) $(JSON_C_CFLAGS) $(CFLAGS) -Wno-format -I./ -o test-json-c-get-a  $(JSON_C_LDFLAGS) $(LDFLAGS)

test-json-c-array-root: tests/json-c/root-array.c $(EXTRA_FILES) csonpath_json-c.h csonpath.h csonpath_do.h
	$(CC) tests/json-c/root-array.c  $(EXTRA_FILES) $(JSON_C_CFLAGS) $(CFLAGS) -Wno-format -I./ -o test-json-c-array-root  $(JSON_C_LDFLAGS) $(LDFLAGS)

test-json-update: tests/json-c/set-a.c csonpath_json-c.h csonpath.h csonpath_do.h
	$(CC) tests/json-c/set-a.c $(EXTRA_FILES) $(JSON_C_CFLAGS) $(CFLAGS) -Wno-format -I./ -o test-json-update  $(JSON_C_LDFLAGS) $(LDFLAGS)

test-json-filter: tests/json-c/filter.c csonpath_json-c.h csonpath.h csonpath_do.h
	$(CC) tests/json-c/filter.c $(EXTRA_FILES) $(JSON_C_CFLAGS) $(CFLAGS) -Wno-format -I./ -o test-json-filter  $(JSON_C_LDFLAGS) $(LDFLAGS)

test-json-filter-exist: tests/json-c/filter-exist.c csonpath_json-c.h csonpath.h csonpath_do.h
	$(CC) tests/json-c/filter-exist.c $(EXTRA_FILES) $(JSON_C_CFLAGS) $(CFLAGS) -Wno-format -I./ -o test-json-filter-exist $(JSON_C_LDFLAGS) $(LDFLAGS)

test-json-subpath: tests/json-c/subpath.c csonpath_json-c.h csonpath.h csonpath_do.h
	$(CC) tests/json-c/subpath.c $(EXTRA_FILES) $(JSON_C_CFLAGS) $(CFLAGS) -Wno-format -I./ -o test-json-subpath  $(JSON_C_LDFLAGS) $(LDFLAGS)

test-json-filter-and-missing-key: tests/json-c/filter-and-missing-key.c csonpath_json-c.h csonpath.h csonpath_do.h
	$(CC) tests/json-c/filter-and-missing-key.c $(EXTRA_FILES) $(JSON_C_CFLAGS) $(CFLAGS) -Wno-format -I./ -o test-json-filter-and-missing-key  $(JSON_C_LDFLAGS) $(LDFLAGS)

test-json-get-array-big-index: tests/json-c/get-array-big-index.c csonpath_json-c.h csonpath.h csonpath_do.h
	$(CC) tests/json-c/get-array-big-index.c $(EXTRA_FILES) $(JSON_C_CFLAGS) $(CFLAGS) -Wno-format -I./ -o test-json-get-array-big-index  $(JSON_C_LDFLAGS) $(LDFLAGS)

test-json-union: tests/json-c/union.c csonpath_json-c.h csonpath.h csonpath_do.h
	$(CC) tests/json-c/union.c $(EXTRA_FILES) $(JSON_C_CFLAGS) $(CFLAGS) -Wno-format -I./ -o test-json-union  $(JSON_C_LDFLAGS) $(LDFLAGS)

test-json-audit-bugs: tests/json-c/audit-bugs.c csonpath_json-c.h csonpath.h csonpath_do.h
	$(CC) tests/json-c/audit-bugs.c $(EXTRA_FILES) $(JSON_C_CFLAGS) $(CFLAGS) -Wno-format -I./ -o test-json-audit-bugs  $(JSON_C_LDFLAGS) $(LDFLAGS)

test-json-crash-vectors: tests/json-c/crash-vectors.c csonpath_json-c.h csonpath.h csonpath_do.h
	$(CC) tests/json-c/crash-vectors.c $(EXTRA_FILES) $(JSON_C_CFLAGS) $(CFLAGS) -Wno-format -I./ -o test-json-crash-vectors  $(JSON_C_LDFLAGS) $(LDFLAGS)

test-json-my-fuzz: tests/json-c/my_fuzz.c csonpath_json-c.h csonpath_my_fuzzing.h csonpath.h csonpath_do.h
	$(CC) tests/json-c/my_fuzz.c $(EXTRA_FILES) $(JSON_C_CFLAGS) $(CFLAGS) -Wno-format -I./ -o test-json-my-fuzz $(JSON_C_LDFLAGS) $(LDFLAGS)

test-json-regex-overflow: tests/json-c/regex-overflow.c csonpath_json-c.h csonpath.h csonpath_do.h
	$(CC) tests/json-c/regex-overflow.c $(EXTRA_FILES) $(JSON_C_CFLAGS) $(CFLAGS) -Wno-format -I./ -o test-json-regex-overflow $(JSON_C_LDFLAGS) $(LDFLAGS)

test-json-long-deep-keys: tests/json-c/long-deep-keys.c csonpath_json-c.h csonpath.h csonpath_do.h
	$(CC) tests/json-c/long-deep-keys.c $(EXTRA_FILES) $(JSON_C_CFLAGS) $(CFLAGS) -Wno-format -I./ -o test-json-long-deep-keys $(JSON_C_LDFLAGS) $(LDFLAGS)

# Regression reproducer for the filter operand bytecode-walk: every case must
# complete (no hang, no SIGBUS/SIGSEGV).
test-json-repro-filter-walker: tests/json-c/repro-filter-walker.c csonpath_json-c.h csonpath.h csonpath_do.h
	$(CC) tests/json-c/repro-filter-walker.c $(EXTRA_FILES) $(JSON_C_CFLAGS) $(CFLAGS) -Wno-format -I./ -o test-json-repro-filter-walker $(JSON_C_LDFLAGS) $(LDFLAGS)

test-yyjson: tests/yyjson/test-yyjson.c csonpath_yyjson_const.h csonpath.h csonpath_do.h
	$(CC) tests/yyjson/test-yyjson.c $(EXTRA_FILES) $(YYJSON_CFLAGS) $(CFLAGS) -Wno-format -I./ -o test-yyjson $(YYJSON_LDFLAGS) $(LDFLAGS)

test-yyjson-mixed: tests/yyjson/test-yyjson-mixed.c csonpath_yyjson.h csonpath_yyjson_const.h csonpath_yyjson_mut.h csonpath.h csonpath_do.h
	$(CC) tests/yyjson/test-yyjson-mixed.c $(EXTRA_FILES) $(YYJSON_CFLAGS) $(CFLAGS) -Wno-format -I./ -o test-yyjson-mixed $(YYJSON_LDFLAGS) $(LDFLAGS)

test-multi-backend-prefix: tests/multi-backend-prefix.c csonpath_json-c.h csonpath_yyjson.h csonpath_yyjson_const.h csonpath_yyjson_mut.h csonpath.h csonpath_do.h
	$(CC) tests/multi-backend-prefix.c $(EXTRA_FILES) $(JSON_C_CFLAGS) $(YYJSON_CFLAGS) $(CFLAGS) -Wno-format -I./ -o test-multi-backend-prefix $(JSON_C_LDFLAGS) $(YYJSON_LDFLAGS) $(LDFLAGS)

tests-c: test-json-c-get-a test-json-update test-json-filter test-json-filter-exist test-json-subpath test-json-c-array-root test-json-filter-and-missing-key test-json-get-array-big-index test-json-union test-json-audit-bugs test-json-crash-vectors test-yyjson test-yyjson-mixed test-json-my-fuzz test-multi-backend-prefix test-json-regex-overflow test-json-long-deep-keys test-json-repro-filter-walker
	./test-json-c-get-a
	./test-json-update
	./test-json-filter
	./test-json-filter-exist
	./test-json-subpath
	./test-json-c-array-root
	./test-json-filter-and-missing-key
	./test-json-get-array-big-index
	./test-json-union
	./test-json-audit-bugs
	./test-json-crash-vectors
	./test-yyjson
	./test-yyjson-mixed
	./test-json-my-fuzz
	./test-multi-backend-prefix
	./test-json-regex-overflow
	./test-json-long-deep-keys
	./test-json-repro-filter-walker 2>/dev/null

# csonpathBetterDeal native tests.  -O2 is the default because the computed-goto
# dispatch is optimisation-sensitive (label merging, jump threading); use
# `make CBD_OPT=-O0 cbd-tests` to debug.
CBD_DEPS   = csonpath_better_deal.h cbd-extra.h csonpath_json-c.h csonpath.h csonpath_do.h
CBD_OPT   ?= -O2
CBD_CFLAGS = $(CFLAGS) $(CBD_OPT) -I./ $(JSON_C_CFLAGS)

cbd-cp: tests/cbd/cbd-cp.c $(CBD_DEPS)
	$(CC) $(CBD_CFLAGS) $< -o $@ $(JSON_C_LDFLAGS) $(LDFLAGS)

cbd-error: tests/cbd/cbd-error.c $(CBD_DEPS)
	$(CC) $(CBD_CFLAGS) $< -o $@ $(JSON_C_LDFLAGS) $(LDFLAGS)

cbd-dispatch: tests/cbd/cbd-dispatch.c $(CBD_DEPS)
	$(CC) $(CBD_CFLAGS) $< -o $@ $(JSON_C_LDFLAGS) $(LDFLAGS)

cbd-rm: tests/cbd/cbd-rm.c $(CBD_DEPS)
	$(CC) $(CBD_CFLAGS) $< -o $@ $(JSON_C_LDFLAGS) $(LDFLAGS)

cbd-tests: cbd-dispatch cbd-cp cbd-error cbd-rm
	./cbd-cp
	./cbd-error
	./cbd-rm
	./cbd-dispatch

csonpath: cli/csonpath_cli.c csonpath_json-c.h csonpath.h csonpath_do.h
	$(CC) cli/csonpath_cli.c $(EXTRA_FILES) $(JSON_C_CFLAGS) $(CFLAGS) -I./ -o csonpath $(JSON_C_LDFLAGS) $(LDFLAGS)

tests-cli: csonpath
	bash tests/cli/run.sh

pip-dev:
	pip install -e .[dev] --force-reinstall

tests-py: pip-dev
	python -m pytest

tests-rust:
	cargo test --manifest-path rust/Cargo.toml

cov:
	$(MAKE) clean
	rm -rf coverage-c coverage-c.html coverage-py coverage-rust build
	find . -name '*.gcov' -delete
	$(MAKE) CFLAGS='--coverage -O0 -g' LDFLAGS='--coverage' tests-c
	$(MAKE) CFLAGS='--coverage -O0 -g' LDFLAGS='--coverage' csonpath
	bash tests/cli/run.sh ./csonpath
	CFLAGS='--coverage -O0' LDFLAGS='--coverage' python setup.py build_ext --inplace --force
	python -m coverage run -m pytest
	python -m coverage html -d coverage-py
	python -m gcovr -r . \
		--gcov-object-directory "$$(ls -d build/temp.* 2>/dev/null | head -1)" \
		--filter 'csonpath\.h' --filter 'csonpath_do\.h' --filter 'csonpath_python\.c' \
		--html-details coverage-c.html
	PATH="$$HOME/.cargo/bin:$$PATH" \
		LLVM_COV="$$(find $$HOME/.rustup/toolchains -name llvm-cov -print -quit)" \
		LLVM_PROFDATA="$$(find $$HOME/.rustup/toolchains -name llvm-profdata -print -quit)" \
		cargo llvm-cov --manifest-path rust/Cargo.toml --html --output-dir coverage-rust
	@echo "Coverage reports:"
	@echo "  coverage-c.html"
	@echo "  coverage-py/index.html"
	@echo "  coverage-rust/html/index.html"

tests: tests-py tests-c cbd-tests tests-cli tests-rust

clean:
	rm -rvf test-json-c-get-a test-json-update test-json-filter test-json-filter-exist test-json-subpath test-json-c-array-root test-json-filter-and-missing-key test-json-get-array-big-index test-json-union test-json-audit-bugs test-json-crash-vectors test-yyjson test-yyjson-mixed test-json-my-fuzz test-multi-backend-prefix test-json-regex-overflow test-json-long-deep-keys test-json-repro-filter-walker csonpath cbd-cp cbd-error cbd-rm cbd-dispatch
	find . -name '*.gcda' -delete
	find . -name '*.gcno' -delete

