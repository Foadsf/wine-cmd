/*
 * Non-Windows half of the forced include: every C runtime function programs/cmd uses is
 * renamed to the port's 16-bit-wchar_t implementation (port/src/crt.c), so nothing binds to
 * the host libc's 32-bit wide functions or its FILE.
 *
 * This library is free software; you can redistribute it and/or modify it under the terms of
 * the GNU Lesser General Public License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */
#ifndef CMDPORT_POSIX_H
#define CMDPORT_POSIX_H

/* Wine defines this only for its own build (__WINESRC__), which the port cannot use: the
 * __WINESRC__ inlines read the Windows thread block. */
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))

#define _wfopen     cmdport__wfopen
#define _wpopen     cmdport__wpopen
#define _wsplitpath cmdport__wsplitpath
#define fclose      cmdport_fclose
#define feof        cmdport_feof
#define fgetws      cmdport_fgetws
/* stdio the applets (find, findstr, reg...) use: never the host libc's, whose FILE differs */
#define fgets       cmdport_fgets
#define fputs       cmdport_fputs
#define fread       cmdport_fread
#define putc        cmdport_putc
#define _pclose     cmdport_pclose
#define _vsnwprintf cmdport__vsnwprintf
#define sprintf     cmdport_sprintf
#define wcscat      cmdport_wcscat
#define wcschr      cmdport_wcschr
#define wcscmp      cmdport_wcscmp
#define wcscpy      cmdport_wcscpy
#define wcscspn     cmdport_wcscspn
#define wcsspn      cmdport_wcsspn
#define _wcsicmp    cmdport_wcsicmp
#define wcslen      cmdport_wcslen
#define wcsnlen     cmdport_wcsnlen
#define _wcslwr     cmdport_wcslwr
#define wcsncat_s   cmdport_wcsncat_s
#define wcsncmp     cmdport_wcsncmp
#define wcsncpy     cmdport_wcsncpy
#define wcsncpy_s   cmdport_wcsncpy_s
#define wcscpy_s    cmdport_wcscpy_s
#define wcscat_s    cmdport_wcscat_s
#define _wcsnicmp   cmdport_wcsnicmp
#define wcspbrk     cmdport_wcspbrk
#define wcsrchr     cmdport_wcsrchr
#define _wcsrev     cmdport_wcsrev
#define wcsstr      cmdport_wcsstr
#define wcstol      cmdport_wcstol
#define wcstoul     cmdport_wcstoul
#define _wtoi       cmdport__wtoi
#define _wtol       cmdport__wtol
#define _wcsupr     cmdport_wcsupr
#define _wcsdup     cmdport_wcsdup
#define wcstok      cmdport_wcstok
#define iswalpha    cmdport_iswalpha
#define iswalnum    cmdport_iswalnum
#define iswdigit    cmdport_iswdigit
#define iswprint    cmdport_iswprint
#define iswspace    cmdport_iswspace
#define iswupper    cmdport_iswupper
#define iswlower    cmdport_iswlower
#define iswxdigit   cmdport_iswxdigit
#define towlower    cmdport_towlower
#define towupper    cmdport_towupper
#define _time64     cmdport_time
#define rand        cmdport_rand
#define srand       cmdport_srand
#define qsort       cmdport_qsort
#define malloc      cmdport_malloc
#define calloc      cmdport_calloc
#define realloc     cmdport_realloc
#define free        cmdport_free
#define memchr      cmdport_memchr
#define memcpy      cmdport_memcpy
#define memmove     cmdport_memmove
#define memset      cmdport_memset
#define memcmp      cmdport_memcmp
#define strlen      cmdport_strlen
#define strcpy      cmdport_strcpy
#define strcmp      cmdport_strcmp
#define strchr      cmdport_strchr
#define strrchr     cmdport_strrchr
#define strncmp     cmdport_strncmp
#define strpbrk     cmdport_strpbrk
#define strstr      cmdport_strstr
/* ctype: Wine's prototypes are ms_abi on x86_64, so the host libc's must never be called */
#define isalnum     cmdport_isalnum
#define isalpha     cmdport_isalpha
#define isdigit     cmdport_isdigit
#define islower     cmdport_islower
#define isprint     cmdport_isprint
#define isspace     cmdport_isspace
#define isupper     cmdport_isupper
#define isxdigit    cmdport_isxdigit
#define tolower     cmdport_tolower
#define toupper     cmdport_toupper
#define atoi        cmdport_atoi
#define getenv      cmdport_getenv
#define exit        cmdport_exit

#endif
