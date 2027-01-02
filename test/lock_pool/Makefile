## kc3
## Copyright from 2022 to 2027 kmx.io <contact@kmx.io>
##
## Permission is hereby granted to use this software granted the above
## copyright notice and this permission paragraph are included in all
## copies and substantial portions of this software.
##
## THIS SOFTWARE IS PROVIDED "AS-IS" WITHOUT ANY GUARANTEE OF
## PURPOSE AND PERFORMANCE. IN NO EVENT WHATSOEVER SHALL THE
## AUTHOR BE CONSIDERED LIABLE FOR THE USE AND PERFORMANCE OF
## THIS SOFTWARE.

all: test test_debug

include ../config.mk

POOL_SRC = ${SRC_TOP}/test/lock_pool
POOL_LIB = ${SRC_TOP}/libkc3
POOL_INCLUDE = -I${SRC_TOP} -iquote ${POOL_LIB} -iquote .build \
	-iquote ${POOL_SRC}
POOL_ALLOC = -include ${POOL_SRC}/probe.h \
	-Dcalloc=pool_test_calloc -Dfree=pool_test_free
POOL_NATIVE = -include ${POOL_SRC}/probe.h \
	-Dpthread_mutex_init=pool_test_mutex_init \
	-Dpthread_mutex_destroy=pool_test_mutex_destroy \
	-Dpthread_rwlock_init=pool_test_rwlock_init \
	-Dpthread_rwlock_destroy=pool_test_rwlock_destroy
POOL_HEADERS = ${POOL_SRC}/probe.h ${POOL_LIB}/types.h \
	${POOL_LIB}/uw.h ${POOL_LIB}/lock_pool.h \
	${POOL_LIB}/mutex.h ${POOL_LIB}/rwlock.h \
	.build/pool__mutex.h .build/pool__rwlock.h .build/pool__uw.h
POOL_GENERATED = .build/pool__mutex.c .build/pool__rwlock.c \
	.build/pool__uw.c
POOL_OBJECTS = .build/pool__mutex.main.o .build/pool__rwlock.main.o \
	.build/pool__uw.main.o
POOL_OBJECTS_DEBUG = .build/pool__mutex.debug.o \
	.build/pool__rwlock.debug.o .build/pool__uw.debug.o
POOL_LINK = -L${BUILD_TOP}/libkc3 -Wl,-rpath,${BUILD_TOP}/libkc3
POOL_LIFECYCLE = ${POOL_SRC}/lifecycle.c ${POOL_SRC}/objects.c \
	${POOL_SRC}/owners.c

gen:
	${MAKE} -C ${BUILD_TOP}/libkc3 gen
	sh ${POOL_SRC}/generation.sh ${SRC_TOP} ${MAKE}

build: gen
	${MAKE} -C ${BUILD_TOP}/libkc3 build
	${MAKE} -f ${POOL_SRC}/Makefile .build/lock_pool_test \
	    .build/lock_pool_lifecycle

debug: gen
	${MAKE} -C ${BUILD_TOP}/libkc3 debug
	${MAKE} -f ${POOL_SRC}/Makefile .build/lock_pool_test_debug \
	    .build/lock_pool_lifecycle_debug

test: build
	./.build/lock_pool_test
	./.build/lock_pool_lifecycle

test_debug: debug
	./.build/lock_pool_test_debug
	./.build/lock_pool_lifecycle_debug

check: test test_debug test_nothread

test_nothread: gen
	${CC} ${CPPFLAGS} ${CFLAGS} ${POOL_INCLUDE} \
	    -UHAVE_PTHREAD -DHAVE_PTHREAD=0 ${POOL_ALLOC} \
	    -c .build/pool__uw.c -o .build/pool__uw.nothread.o
	${CC} ${CPPFLAGS} ${CFLAGS} ${POOL_INCLUDE} \
	    -UHAVE_PTHREAD -DHAVE_PTHREAD=0 \
	    ${POOL_SRC}/main.c ${POOL_SRC}/probe.c \
	    .build/pool__uw.nothread.o -o .build/lock_pool_test_nothread
	./.build/lock_pool_test_nothread

${POOL_OBJECTS}: ${POOL_GENERATED} ${POOL_HEADERS} ${POOL_SRC}/Makefile ../config.mk
	${CC} ${CPPFLAGS} ${CFLAGS} ${POOL_INCLUDE} ${POOL_ALLOC} \
	    -c ${@:.main.o=.c} -o ${@}

${POOL_OBJECTS_DEBUG}: ${POOL_GENERATED} ${POOL_HEADERS} ${POOL_SRC}/Makefile ../config.mk
	${CC} ${CPPFLAGS_DEBUG} ${CFLAGS_DEBUG} ${POOL_INCLUDE} \
	    ${POOL_ALLOC} -c ${@:.debug.o=.c} -o ${@}

.build/lock_pool.main.o: ${POOL_LIB}/lock_pool.c ${POOL_HEADERS} ${POOL_SRC}/Makefile ../config.mk
	${CC} ${CPPFLAGS} ${CFLAGS} ${POOL_INCLUDE} ${POOL_NATIVE} \
	    -c ${POOL_LIB}/lock_pool.c -o ${@}

.build/lock_pool.debug.o: ${POOL_LIB}/lock_pool.c ${POOL_HEADERS} ${POOL_SRC}/Makefile ../config.mk
	${CC} ${CPPFLAGS_DEBUG} ${CFLAGS_DEBUG} ${POOL_INCLUDE} \
	    ${POOL_NATIVE} -c ${POOL_LIB}/lock_pool.c -o ${@}

.build/lock_pool_test: ${POOL_SRC}/main.c ${POOL_SRC}/probe.c ${POOL_HEADERS} ${POOL_OBJECTS} .build/lock_pool.main.o ${BUILD_TOP}/libkc3/libkc3.${LIB_SUFFIX}
	${CC} ${CPPFLAGS} ${CFLAGS} ${POOL_INCLUDE} \
	    ${POOL_SRC}/main.c ${POOL_SRC}/probe.c ${POOL_OBJECTS} \
	    .build/lock_pool.main.o ${POOL_LINK} -lkc3 -o ${@}

.build/lock_pool_test_debug: ${POOL_SRC}/main.c ${POOL_SRC}/probe.c ${POOL_HEADERS} ${POOL_OBJECTS_DEBUG} .build/lock_pool.debug.o ${BUILD_TOP}/libkc3/libkc3_debug.${LIB_SUFFIX}
	${CC} ${CPPFLAGS_DEBUG} ${CFLAGS_DEBUG} ${POOL_INCLUDE} \
	    ${POOL_SRC}/main.c ${POOL_SRC}/probe.c ${POOL_OBJECTS_DEBUG} \
	    .build/lock_pool.debug.o ${POOL_LINK} -lkc3_debug -o ${@}

.build/lock_pool_lifecycle: ${POOL_LIFECYCLE} ${POOL_HEADERS} ${POOL_LIB}/kc3.h ${POOL_LIB}/env.h ${POOL_LIB}/env_fork.h ${BUILD_TOP}/libkc3/libkc3.${LIB_SUFFIX} ${POOL_SRC}/Makefile ../config.mk
	${CC} ${CPPFLAGS} ${CFLAGS} ${POOL_INCLUDE} \
	    ${POOL_LIFECYCLE} ${POOL_LINK} -lkc3 -o ${@}

.build/lock_pool_lifecycle_debug: ${POOL_LIFECYCLE} ${POOL_HEADERS} ${POOL_LIB}/kc3.h ${POOL_LIB}/env.h ${POOL_LIB}/env_fork.h ${BUILD_TOP}/libkc3/libkc3_debug.${LIB_SUFFIX} ${POOL_SRC}/Makefile ../config.mk
	${CC} ${CPPFLAGS_DEBUG} ${CFLAGS_DEBUG} ${POOL_INCLUDE} \
	    ${POOL_LIFECYCLE} ${POOL_LINK} -lkc3_debug -o ${@}

clean::
	rm -rf .build

.PHONY: all build check debug gen test test_debug test_nothread
