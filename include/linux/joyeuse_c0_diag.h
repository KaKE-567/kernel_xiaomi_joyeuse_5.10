/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_JOYEUSE_C0_DIAG_H
#define _LINUX_JOYEUSE_C0_DIAG_H

#include <linux/types.h>

enum joyeuse_c0_kind {
	C0_IRQ_IN = 1,
	C0_IRQ_OUT = 2,
	C0_PIRQ_IN = 3,
	C0_PIRQ_OUT = 4,
	C0_SIRQ_IN = 5,
	C0_SIRQ_OUT = 6,
	C0_WORK_IN = 7,
	C0_WORK_OUT = 8,
	C0_SMC_IN = 9,
	C0_SMC_OUT = 10,
};

#ifdef CONFIG_ARM64
void joyeuse_c0_ev(u32 kind, u32 id, unsigned long fn);
void joyeuse_c0_dump_stack_fp(unsigned long base, unsigned long size,
			      const char *tag);
void joyeuse_c0_dump_rq(void);
void joyeuse_c0_dump(void);
#else
static inline void joyeuse_c0_ev(u32 kind, u32 id, unsigned long fn) {}
static inline void joyeuse_c0_dump_stack_fp(unsigned long base,
					    unsigned long size,
					    const char *tag) {}
static inline void joyeuse_c0_dump_rq(void) {}
static inline void joyeuse_c0_dump(void) {}
#endif

#endif /* _LINUX_JOYEUSE_C0_DIAG_H */
