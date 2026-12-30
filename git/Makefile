## kc3
## Copyright from 2022 to 2026 kmx.io <contact@kmx.io>
##
## Permission is hereby granted to use this software granted the above
## copyright notice and this permission paragraph are included in all
## copies and substantial portions of this software.
##
## THIS SOFTWARE IS PROVIDED "AS-IS" WITHOUT ANY GUARANTEE OF
## PURPOSE AND PERFORMANCE. IN NO EVENT WHATSOEVER SHALL THE
## AUTHOR BE CONSIDERED LIABLE FOR THE USE AND PERFORMANCE OF
## THIS SOFTWARE.

all:
	${MAKE} build
	${MAKE} debug
	if ${HAVE_ASAN}; then ${MAKE} asan; fi
	if ${HAVE_GCOV}; then ${MAKE} cov; fi

include config.mk
include sources.mk

asan:
	${MAKE} ${LIB_ASAN}

build:
	${MAKE} ${LIB}

cov:
	${MAKE} ${LIB_COV}

debug:
	${MAKE} ${LIB_DEBUG}

gcovr:
	gcovr --gcov-executable ${GCOV} --html-details libkc3_git.html

install::
	${INSTALL} -o ${OWNER} -g ${GROUP} -m 0755 -d \
	    ${DESTDIR}${prefix}/include/libkc3/git
	for H in ${HEADERS}; do \
	    ${INSTALL} -o ${OWNER} -g ${GROUP} -m 0644 \
		${SRC_DIR}/$$H \
		${DESTDIR}${prefix}/include/libkc3/git; done

test:
	@set -e; \
	TEST_DIR=$$(mktemp -d /tmp/kc3-git-log.XXXXXXXXXX); \
	trap 'rm -rf "$$TEST_DIR"' EXIT HUP INT TERM; \
	${CC} ${CPPFLAGS} ${CFLAGS} -pthread test/log.c \
	    -o "$$TEST_DIR/log_test" -L../libkc3 ${LIBS}; \
	KC3_DIR="${SRC_TOP}/" \
	    LD_LIBRARY_PATH=../libkc3:$$LD_LIBRARY_PATH \
	    "$$TEST_DIR/log_test" "$$TEST_DIR"

update_sources:
	./update_sources

uninstall::
	rm -rf ${prefix}/include/libkc3/git

.PHONY: \
	all \
	asan \
	build \
	cov \
	debug \
	gen \
	install \
	test \
	update_sources \
