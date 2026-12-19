/* Forced include (/FI) when building QuickJS with clang-cl: alloca lives in <malloc.h> on Windows. */
#ifndef BMOE_QUICKJS_WIN32_COMPAT_H
#define BMOE_QUICKJS_WIN32_COMPAT_H

#include <malloc.h>
#ifndef alloca
#define alloca _alloca
#endif

#endif
