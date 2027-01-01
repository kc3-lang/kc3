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

SED_POOL_UW = sed \
	-e 's/_NAME[$$]/uw/g' \
	-e 's/_TYPE[$$]/uw/g'

pool__uw.h: pool.h.in gen.mk
	${SED_POOL_UW} < pool.h.in > pool__uw.h

pool__uw.c: pool.c.in gen.mk
	${SED_POOL_UW} < pool.c.in > pool__uw.c
