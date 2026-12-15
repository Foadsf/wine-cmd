/*
 * Wine's winnt.h describes the CPUs Windows runs on (x86, x86_64, ARM, ARM64) and stops
 * elsewhere for want of a thread CONTEXT. cmd never inspects one: on other CPUs (riscv64,
 * ppc64le, s390x, loongarch64, mips...) opaque definitions satisfy the declarations.
 *
 * This library is free software; you can redistribute it and/or modify it under the terms of
 * the GNU Lesser General Public License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */
#ifndef CMDPORT_CPU_H
#define CMDPORT_CPU_H

#if !defined(__i386__) && !defined(__x86_64__) && !defined(__arm__) && !defined(__aarch64__) && !defined(_WIN32)

#if defined(__LP64__) && !defined(_WIN64)
#define _WIN64 /* basetsd.h names only the 64-bit CPUs Windows has */
#endif

#define CONTEXT_FULL 0x1

typedef struct _CONTEXT
{
    unsigned int ContextFlags;
    unsigned long long Registers[64];
} CONTEXT, *PCONTEXT;

typedef struct _RUNTIME_FUNCTION
{
    unsigned int BeginAddress;
    unsigned int EndAddress;
    unsigned int UnwindData;
} RUNTIME_FUNCTION, *PRUNTIME_FUNCTION;

typedef struct _KNONVOLATILE_CONTEXT_POINTERS
{
    void *Registers[32];
} KNONVOLATILE_CONTEXT_POINTERS, *PKNONVOLATILE_CONTEXT_POINTERS;

#endif

#endif