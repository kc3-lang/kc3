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

all: build

include config.mk
include sources.mk

build: ${PROG}

clean::
	rm -f ${PROG} ${PROG_ASAN} ${PROG_COV} ${PROG_DEBUG}

distclean:: clean

run: build
	./${PROG} ${ARGS}

update_sources:
	./update_sources

.PHONY: all build run update_sources
