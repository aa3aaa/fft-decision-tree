/* annot.h: bounds annotations for the core's C ABI.
 *
 * With Apple clang's -fbounds-safety these expand to the <ptrcheck.h> attributes, so the compiler
 * checks every access through an annotated pointer. Everywhere else they expand to nothing.
 */
#ifndef FCP_ANNOT_H
#define FCP_ANNOT_H

#if defined(__has_include)
#if __has_include(<ptrcheck.h>)
#include <ptrcheck.h>
#define FCP_HAVE_PTRCHECK 1
#endif
#endif

#if defined(FCP_HAVE_PTRCHECK)
#define FCP_COUNTED_BY(n) __counted_by(n)
#define FCP_SIZED_BY(n) __sized_by(n)
#define FCP_NULL_TERMINATED __null_terminated
#else
#define FCP_COUNTED_BY(n)
#define FCP_SIZED_BY(n)
#define FCP_NULL_TERMINATED
#endif

#endif /* FCP_ANNOT_H */
