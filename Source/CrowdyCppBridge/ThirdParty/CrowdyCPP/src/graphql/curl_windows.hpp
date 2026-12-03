#pragma once

// Drop <windows.h> min/max macros after <curl/curl.h>.
//
// curl.h includes windows.h on MSVC. Unless NOMINMAX is defined before that
// include, windows.h's min and max macros are restored by later standard
// headers (<limits> pushes them, undefines them for its own text, and pops
// them) and then break std::numeric_limits<T>::max() (MSVC C4003, C2589).
// Define NOMINMAX before including curl.h, then include this header after
// the standard headers. The queued-byte cap also calls (max)() so a macro
// that comes back cannot take that call.

#ifdef max
#undef max
#endif
#ifdef min
#undef min
#endif
