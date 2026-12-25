// SPDX-License-Identifier: GPL-2.0-only
/*
 * Temporary bring-up diagnostics for joyeuse (SM7125) on CLO 5.10.
 *
 * Samples every CPU from a pinned hrtimer, measures the real CPU clock, DRAM
 * latency/bandwidth, wakeup and RCU latency, and prints a report at fixed
 * points of the boot. The log only survives as a pstore "dmesg" record, which
 * is written on panic, so the last round panics if system_server never came
 * up. The record is also filled while the kernel runs, for hangs that end with
 * the power key. A second copy goes to the logdump partition, because RAM is
 * lost in a hard reset.
 *
 * Remove together with CONFIG_JOYEUSE_BOOT_DIAG once the desktop boots.
 */

#define pr_fmt(fmt) "jdiag: " fmt

#include <linux/bio.h>
#include <linux/blkdev.h>
#include <linux/clk-provider.h>
#include <linux/completion.h>
#include <linux/crc32.h>
#include <linux/dcache.h>
#include <linux/delay.h>
#include <linux/hash.h>
#include <linux/hrtimer.h>
#include <linux/init.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/irq.h>
#include <linux/irqdesc.h>
#include <linux/irqnr.h>
#include <linux/kdebug.h>
#include <linux/kallsyms.h>
#include <linux/kernel.h>
#include <linux/kernel_stat.h>
#include <linux/kmsg_dump.h>
#include <linux/kthread.h>
#include <linux/ktime.h>
#include <linux/mm.h>
#include <linux/moduleparam.h>
#include <linux/mount.h>
#include <linux/notifier.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/of_platform.h>
#include <linux/perf_event.h>
#include <linux/platform_device.h>
#include <linux/pm_wakeup.h>
#include <linux/prandom.h>
#include <linux/rcupdate_wait.h>
#include <linux/reboot.h>
#include <linux/regmap.h>
#include <linux/sched/clock.h>
#include <linux/sched/debug.h>
#include <linux/sched/signal.h>
#include <linux/slab.h>
#include <linux/smp.h>
#include <linux/sort.h>
#include <linux/stacktrace.h>
#include <linux/uaccess.h>
#include <linux/utsname.h>
#include <linux/vmalloc.h>
#include <linux/vmstat.h>
#include <linux/workqueue.h>
#include <asm/irq_regs.h>
#include <asm/sections.h>
#include <soc/qcom/cmd-db.h>
#include <soc/qcom/tcs.h>
#include <trace/events/clk.h>
#include <trace/events/initcall.h>
#include <trace/events/regulator.h>
#include <trace/events/signal.h>
#include "rpmh-internal.h"
#include "trace-rpmh.h"

#define JD_PERIOD_NS	(3700 * NSEC_PER_USEC)	/* not a multiple of the tick */
#define JD_RING		12288			/* 45 s per buffer */
#define JD_DEPTH	6
#define JD_HASH_BITS	13
#define JD_HASH_SIZE	(1 << JD_HASH_BITS)
#define JD_MAX_IRQ	4096

void ion_compat_diag_dump(void);
void qseecom_diag_dump(void);
bool jdiag_ramoops_start(const char *build);
void jdiag_ramoops_write(const char *s, size_t len);

/* Report times in seconds. Gaps must stay below the ring capacity. */
static const u16 jd_times[] = {
	3, 8, 15, 25, 35, 50, 70, 95, 120, 150, 180
};

struct jd_sample {
	unsigned long ip[JD_DEPTH];
	unsigned long lr;
	pid_t pid;
	u16 weight;
	u8 nr;
	u8 user;
	char comm[TASK_COMM_LEN];
};

struct jd_buf {
	struct jd_sample *s;
	u32 nr;
	u32 lost;
	u32 idle;
	u32 user;
	u32 kern;
	u64 late_ns;
	struct jd_sample late;
};

static const struct {
	u32 type;
	u64 config;
} jd_events[] = {
	{ PERF_TYPE_HARDWARE, PERF_COUNT_HW_CPU_CYCLES },
	{ PERF_TYPE_HARDWARE, PERF_COUNT_HW_INSTRUCTIONS },
	{ PERF_TYPE_RAW, 0x17 },	/* L2D_CACHE_REFILL */
	{ PERF_TYPE_RAW, 0x19 },	/* BUS_ACCESS */
	{ PERF_TYPE_RAW, 0x34 },	/* DTLB_WALK */
	{ PERF_TYPE_RAW, 0x24 },	/* STALL_BACKEND */
};
#define JD_NEV ARRAY_SIZE(jd_events)

struct jd_cpu {
	struct hrtimer timer;
	struct jd_buf buf[2];
	struct jd_sample last;
	u64 last_ns;
	u32 seq;
	struct perf_event *ev[JD_NEV];
	u64 cnt[JD_NEV];
	u64 prev_cnt[JD_NEV];
	u64 prev_irq_ns;
	u64 prev_softirq_ns;
};

struct jd_ent {
	unsigned long key;
	unsigned long start;
	const struct jd_sample *s;
	u32 weight;
	u32 user;
};

struct jd_bench {
	int cpu;
	struct task_struct *task;
	struct completion go;
	struct completion done;
	void **cursor;
	void *copy;
	u32 mhz_max, mhz_avg;
	u32 lat_min, lat_avg, lat_max;
	u32 copy_mbs;
};

static struct jd_cpu *jd_cpus;
static cpumask_t jd_mask;
static int jd_active;
static struct jd_ent *jd_pcs, *jd_funcs, *jd_stacks, *jd_tasks;
static u32 *jd_prev_irq;
static u32 jd_prev_softirq[NR_SOFTIRQS];
static unsigned long *jd_vm, *jd_prev_vm;
static struct jd_bench jd_bench[2] = { { .cpu = 0 }, { .cpu = 6 } };
static void __iomem *jd_osm[3];
static u64 jd_prev_ns;
static bool jd_ready;

static u32 jd_wake_n, jd_wake_max_us;
static u64 jd_wake_sum_us;
static u32 jd_gp_n, jd_gp_max_us, jd_gp_last_us;
static u32 jd_exp_n, jd_exp_max_us, jd_exp_last_us;
static u64 jd_gp_start, jd_exp_start;

/* ---- log that survives a hang ----------------------------------------- */

static DEFINE_RAW_SPINLOCK(jd_live_lock);
static bool jd_live_on;
static cpumask_t jd_watch;

/*
 * Copy new kernel messages to the pstore record. Runs from the sampling timer
 * of every CPU, so one CPU that still takes interrupts is enough.
 */
static void jd_live(void)
{
	static struct kmsg_dumper iter = { .active = true };
	static char line[2048];
	size_t len;
	int i;

	if (!READ_ONCE(jd_live_on) || !raw_spin_trylock(&jd_live_lock))
		return;
	for (i = 0; i < 4; i++) {
		if (!kmsg_dump_get_line(&iter, true, line, sizeof(line), &len))
			break;
		jdiag_ramoops_write(line, len);
	}
	raw_spin_unlock(&jd_live_lock);
}

/*
 * End this boot, but first give the log on the flash time to catch up. The
 * sampling timer of any CPU does the rest.
 */
static char jd_end_msg[64];
static u64 jd_end_ns;

static void jd_end(const char *fmt, ...)
{
	static atomic_t once = ATOMIC_INIT(0);
	va_list args;

	if (atomic_xchg(&once, 1))
		return;
	va_start(args, fmt);
	vscnprintf(jd_end_msg, sizeof(jd_end_msg), fmt, args);
	va_end(args);
	pr_emerg("ending this boot in 4 s: %s\n", jd_end_msg);
	smp_store_release(&jd_end_ns, ktime_get_ns() + 4ULL * NSEC_PER_SEC);
}

/* A CPU that took no timer for 20 s hangs on the bus and never comes back */
static void jd_check_cpus(u64 now)
{
	u64 end = smp_load_acquire(&jd_end_ns);
	int cpu;

	if (end && now > end)
		panic("%s", jd_end_msg);

	/* Later the CPU may just have slept through a suspend */
	if (!READ_ONCE(jd_live_on) || now > 300 * NSEC_PER_SEC)
		return;
	for_each_cpu(cpu, &jd_watch) {
		u64 last = READ_ONCE(jd_cpus[cpu].last_ns);

		if (!cpu_online(cpu)) {
			cpumask_clear_cpu(cpu, &jd_watch);
			continue;
		}
		if (last && (s64)(now - last) > (s64)(20 * NSEC_PER_SEC))
			jd_end("BOOT_DIAG_CPU%d_HUNG", cpu);
	}
}

/* ---- sampler ---------------------------------------------------------- */

static void jd_capture(struct jd_sample *s, struct pt_regs *regs)
{
	s->pid = current->pid;
	memcpy(s->comm, current->comm, TASK_COMM_LEN);
	s->nr = 0;
	s->lr = 0;
	s->user = !regs || user_mode(regs);
	if (!s->user) {
		s->nr = stack_trace_save_regs(regs, s->ip, JD_DEPTH, 0);
		s->lr = regs->regs[30];
	}
}

static enum hrtimer_restart jd_tick(struct hrtimer *t)
{
	struct jd_cpu *c = container_of(t, struct jd_cpu, timer);
	struct jd_buf *b = &c->buf[READ_ONCE(jd_active)];
	u64 now = ktime_get_ns();
	s64 late = now - ktime_to_ns(hrtimer_get_expires(t));
	u64 runs;
	int i;

	jd_capture(&c->last, get_irq_regs());
	c->last_ns = now;
	runs = hrtimer_forward_now(t, ns_to_ktime(JD_PERIOD_NS));
	c->last.weight = min_t(u64, max_t(u64, runs, 1), U16_MAX);

	if (late > 0 && late > b->late_ns) {
		b->late_ns = late;
		b->late = c->last;
	}

	if (is_idle_task(current) && !softirq_count()) {
		b->idle += c->last.weight;
	} else {
		if (c->last.user)
			b->user += c->last.weight;
		else
			b->kern += c->last.weight;
		if (b->nr < JD_RING)
			b->s[b->nr++] = c->last;
		else
			b->lost++;
	}

	if (!(++c->seq & 15)) {
		for (i = 0; i < JD_NEV; i++) {
			u64 v;

			if (c->ev[i] &&
			    !perf_event_read_local(c->ev[i], &v, NULL, NULL))
				c->cnt[i] = v;
		}
	}
	jd_live();
	if (!(c->seq & 255))
		jd_check_cpus(now);
	return HRTIMER_RESTART;
}

static void jd_start_cpu(void *unused)
{
	struct jd_cpu *c = &jd_cpus[smp_processor_id()];

	hrtimer_init(&c->timer, CLOCK_MONOTONIC, HRTIMER_MODE_REL_PINNED);
	c->timer.function = jd_tick;
	hrtimer_start(&c->timer, ns_to_ktime(JD_PERIOD_NS),
		      HRTIMER_MODE_REL_PINNED);
}

/* ---- aggregation (also used from panic, so no sleeping) ---------------- */

static struct jd_ent *jd_find(struct jd_ent *tbl, unsigned long key)
{
	u32 h = hash_long(key, JD_HASH_BITS);
	int i;

	for (i = 0; i < 64; i++) {
		struct jd_ent *e = &tbl[(h + i) & (JD_HASH_SIZE - 1)];

		if (e->key == key)
			return e;
		if (!e->key) {
			e->key = key;
			return e;
		}
	}
	return NULL;
}

static struct jd_ent *jd_top(struct jd_ent *tbl)
{
	struct jd_ent *best = NULL;
	int i;

	for (i = 0; i < JD_HASH_SIZE; i++)
		if (tbl[i].weight && (!best || tbl[i].weight > best->weight))
			best = &tbl[i];
	return best;
}

static unsigned long jd_func_start(unsigned long pc)
{
	struct jd_ent *e = jd_find(jd_pcs, pc);
	unsigned long size, off;

	if (e && e->start)
		return e->start;
	if (!kallsyms_lookup_size_offset(pc, &size, &off))
		off = 0;
	if (e)
		e->start = pc - off;
	return pc - off;
}

static void jd_print_sample(const char *tag, int cpu, const struct jd_sample *s)
{
	if (s->user) {
		pr_emerg("%s cpu%d %s/%d user\n", tag, cpu, s->comm, s->pid);
		return;
	}
	pr_emerg("%s cpu%d %s/%d %pS lr=%pS < %pS < %pS < %pS < %pS\n",
		 tag, cpu, s->comm, s->pid,
		 (void *)s->ip[0], (void *)s->lr,
		 s->nr > 1 ? (void *)s->ip[1] : NULL,
		 s->nr > 2 ? (void *)s->ip[2] : NULL,
		 s->nr > 3 ? (void *)s->ip[3] : NULL,
		 s->nr > 4 ? (void *)s->ip[4] : NULL);
}

static void jd_profile(int idx, int nfunc, int nstack, int ntask)
{
	size_t bytes = JD_HASH_SIZE * sizeof(struct jd_ent);
	u32 total = 0;
	int cpu, i, j;

	memset(jd_pcs, 0, bytes);
	memset(jd_funcs, 0, bytes);
	memset(jd_stacks, 0, bytes);
	memset(jd_tasks, 0, bytes);

	for_each_cpu(cpu, &jd_mask) {
		struct jd_buf *b = &jd_cpus[cpu].buf[idx];
		u32 nr = min_t(u32, READ_ONCE(b->nr), JD_RING);

		for (i = 0; i < nr; i++) {
			const struct jd_sample *s = &b->s[i];
			unsigned long key;
			struct jd_ent *e;

			total += s->weight;
			e = jd_find(jd_tasks, (unsigned long)s->pid + 1);
			if (e) {
				e->s = s;
				e->weight += s->weight;
				if (s->user)
					e->user += s->weight;
			}
			if (s->user || !s->nr)
				continue;

			key = jd_func_start(s->ip[0]);
			e = jd_find(jd_funcs, key);
			if (e)
				e->weight += s->weight;
			/* lr names the caller of a leaf function; else it is noise */
			if (core_kernel_text(s->lr))
				key = hash_long(key, 64) ^ jd_func_start(s->lr);
			for (j = 1; j < s->nr; j++)
				key = hash_long(key, 64) ^ s->ip[j];
			e = jd_find(jd_stacks, key ?: 1);
			if (e) {
				e->s = s;
				e->weight += s->weight;
			}
		}
	}

	/* One unit is one 3.7 ms period of one CPU. */
	pr_emerg("PROFILE busy_ms=%u\n", total * 37 / 10);
	for (i = 0; i < ntask; i++) {
		struct jd_ent *e = jd_top(jd_tasks);

		if (!e)
			break;
		pr_emerg("TASK %6u ms (user %u) %s/%d\n", e->weight * 37 / 10,
			 e->user * 37 / 10, e->s->comm, e->s->pid);
		e->weight = 0;
	}
	for (i = 0; i < nfunc; i++) {
		struct jd_ent *e = jd_top(jd_funcs);

		if (!e)
			break;
		pr_emerg("FUNC %6u ms %ps\n", e->weight * 37 / 10,
			 (void *)e->key);
		e->weight = 0;
	}
	for (i = 0; i < nstack; i++) {
		struct jd_ent *e = jd_top(jd_stacks);

		if (!e)
			break;
		pr_emerg("STACK %5u ms %s: %ps lr=%ps < %ps < %ps < %ps < %ps < %ps\n",
			 e->weight * 37 / 10, e->s->comm,
			 (void *)e->s->ip[0], (void *)e->s->lr,
			 e->s->nr > 1 ? (void *)e->s->ip[1] : NULL,
			 e->s->nr > 2 ? (void *)e->s->ip[2] : NULL,
			 e->s->nr > 3 ? (void *)e->s->ip[3] : NULL,
			 e->s->nr > 4 ? (void *)e->s->ip[4] : NULL,
			 e->s->nr > 5 ? (void *)e->s->ip[5] : NULL);
		e->weight = 0;
	}
}

static void jd_cpu_now(u64 now)
{
	int cpu;

	for_each_cpu(cpu, &jd_mask) {
		struct jd_cpu *c = &jd_cpus[cpu];
		u64 age = now - READ_ONCE(c->last_ns);

		if ((s64)age > 200 * NSEC_PER_MSEC)
			pr_emerg("cpu%d has not taken its sampling timer for %llu ms\n",
				 cpu, div_u64(age, NSEC_PER_MSEC));
		jd_print_sample("NOW", cpu, &c->last);
	}
}

/* ---- latency and bandwidth benchmarks --------------------------------- */

static noinline u64 jd_burst_cycles(void)
{
	unsigned long x = 0, flags;
	u32 n = 2048;
	u64 t;

	local_irq_save(flags);
	t = ktime_get_ns();
	/* 131072 dependent adds: one cycle each on both core types */
	asm volatile("1:\n"
		     "	.rept	64\n"
		     "	add	%0, %0, #1\n"
		     "	.endr\n"
		     "	subs	%w1, %w1, #1\n"
		     "	b.ne	1b\n"
		     : "+r" (x), "+r" (n) : : "cc");
	t = ktime_get_ns() - t;
	local_irq_restore(flags);
	return t;
}

static noinline u64 jd_burst_chase(struct jd_bench *b)
{
	void **p = b->cursor;
	unsigned long flags;
	u64 t;
	int i;

	local_irq_save(flags);
	t = ktime_get_ns();
	for (i = 0; i < 1000; i++)
		p = READ_ONCE(*p);
	t = ktime_get_ns() - t;
	local_irq_restore(flags);
	b->cursor = p;
	return t;
}

static int jd_bench_fn(void *data)
{
	struct jd_bench *b = data;

	for (;;) {
		u64 t, min = U64_MAX, max = 0, sum = 0;
		int i;

		if (wait_for_completion_interruptible(&b->go))
			continue;

		for (i = 0; i < 8; i++) {
			t = max_t(u64, jd_burst_cycles(), 1);
			min = min(min, t);
			sum += t;
			cond_resched();
		}
		b->mhz_max = div64_u64(131072ULL * 1000, min);
		b->mhz_avg = div64_u64(131072ULL * 1000 * 8, sum);

		min = U64_MAX;
		sum = 0;
		for (i = 0; b->cursor && i < 16; i++) {
			t = jd_burst_chase(b);
			min = min(min, t);
			max = max(max, t);
			sum += t;
			cond_resched();
		}
		b->lat_min = div_u64(min, 1000);
		b->lat_avg = div_u64(sum, 16 * 1000);
		b->lat_max = div_u64(max, 1000);

		min = U64_MAX;
		for (i = 0; b->copy && i < 4; i++) {
			t = ktime_get_ns();
			memcpy(b->copy, b->copy + SZ_1M, SZ_1M);
			t = max_t(u64, ktime_get_ns() - t, 1);
			min = min(min, t);
			cond_resched();
		}
		b->copy_mbs = div64_u64((u64)SZ_1M * 1000, min);
		complete(&b->done);
	}
	return 0;
}

/* Sattolo: a single random cycle through every cache line of mem */
static void jd_chain(void *mem, u32 *idx, u32 n)
{
	u32 i;

	for (i = 0; i < n; i++)
		idx[i] = i;
	for (i = n - 1; i > 0; i--) {
		u32 j = prandom_u32_max(i);	/* swap() evaluates twice */

		swap(idx[i], idx[j]);
	}
	for (i = 0; i < n; i++)
		*(void **)(mem + i * 64) = mem + idx[i] * 64;
}

static int __init jd_bench_init(struct jd_bench *b)
{
	const u32 n = SZ_4M / 64;
	void *mem = (void *)__get_free_pages(GFP_KERNEL, get_order(SZ_4M));
	u32 *idx = vmalloc(array_size(n, sizeof(*idx)));

	init_completion(&b->go);
	init_completion(&b->done);
	b->copy = (void *)__get_free_pages(GFP_KERNEL, get_order(SZ_2M));
	if (mem && idx) {
		jd_chain(mem, idx, n);
		b->cursor = mem;
	}
	vfree(idx);

	b->task = kthread_create(jd_bench_fn, b, "jd_bench%d", b->cpu);
	if (IS_ERR(b->task))
		return PTR_ERR(b->task);
	kthread_bind(b->task, b->cpu);
	wake_up_process(b->task);
	return 0;
}

static int jd_wake_fn(void *unused)
{
	for (;;) {
		u64 t = ktime_get_ns();
		u32 us;

		usleep_range(1000, 1000);
		us = div_u64(ktime_get_ns() - t, 1000) - 1000;
		jd_wake_n++;
		jd_wake_sum_us += us;
		jd_wake_max_us = max(jd_wake_max_us, us);
		msleep(40);
	}
	return 0;
}

static int jd_rcu_fn(void *unused)
{
	for (;;) {
		u32 us;

		jd_gp_start = ktime_get_ns();
		wait_rcu_gp(call_rcu);
		us = div_u64(ktime_get_ns() - jd_gp_start, 1000);
		jd_gp_start = 0;
		jd_gp_n++;
		jd_gp_last_us = us;
		jd_gp_max_us = max(jd_gp_max_us, us);

		jd_exp_start = ktime_get_ns();
		synchronize_rcu_expedited();
		us = div_u64(ktime_get_ns() - jd_exp_start, 1000);
		jd_exp_start = 0;
		jd_exp_n++;
		jd_exp_last_us = us;
		jd_exp_max_us = max(jd_exp_max_us, us);
		msleep(200);
	}
	return 0;
}

/* ---- memory latency timeline ------------------------------------------- */

/*
 * One thread measures DRAM latency every 2 ms from core_initcall on. When it
 * changes for good, the kernel events recorded in between are printed: that is
 * the bus vote, clock, regulator or driver that did it.
 *
 * local_clock() is used throughout: it reads the arch counter from the start,
 * while ktime has jiffy resolution until the clocksource switches at 0.26 s.
 */
#define JD_MARKS	4096
#define JD_MEM_LOADS	128
#define JD_TL_MS	25
#define JD_TL_N		160	/* first 4 s */

struct jd_mark {
	u64 ns;
	const char *kind;
	unsigned long a;
	u32 b;
	char name[36];
};

static struct jd_mark *jd_marks;
static atomic_t jd_mark_nr;
static struct {
	u32 sum, max, n;
} jd_tl[JD_TL_N], jd_mem_cur;
static u32 jd_mem_base;

/* Self test: pretend that memory is slow for 1 s, starting at this second */
static uint jd_fake;
core_param(jdiag_fake, jd_fake, uint, 0444);

static void jd_mark(const char *kind, const char *name, unsigned long a, u32 b)
{
	struct jd_mark *m;

	m = &jd_marks[(u32)(atomic_inc_return(&jd_mark_nr) - 1) % JD_MARKS];
	m->ns = local_clock();
	m->kind = kind;
	m->a = a;
	m->b = b;
	strscpy(m->name, name ? name : "", sizeof(m->name));
}

static void jd_tp_initcall(void *data, initcall_t func)
{
	jd_mark("initcall", NULL, (unsigned long)func, 0);
}

static void jd_tp_reg_on(void *data, const char *name)
{
	jd_mark("reg on", name, 0, 0);
}

static void jd_tp_reg_off(void *data, const char *name)
{
	jd_mark("reg off", name, 0, 0);
}

/* The name is the first member of the private struct clk_core */
static void jd_tp_clk_on(void *data, struct clk_core *core)
{
	jd_mark("clk on", *(const char **)core, 0, 0);
}

static void jd_tp_clk_off(void *data, struct clk_core *core)
{
	jd_mark("clk off", *(const char **)core, 0, 0);
}

static void jd_tp_clk_rate(void *data, struct clk_core *core,
			   unsigned long rate)
{
	jd_mark("clk rate", *(const char **)core, rate, 0);
}

static void jd_tp_rpmh(void *data, struct rsc_drv *d, int m, int n, u32 h,
		       const struct tcs_cmd *c)
{
	jd_mark("rpmh", d->name, c->addr, c->data);
}

static int jd_bus_event(struct notifier_block *nb, unsigned long ev, void *ptr)
{
	switch (ev) {
	case BUS_NOTIFY_BIND_DRIVER:
		jd_mark("probe", dev_name(ptr), 0, 0);
		break;
	case BUS_NOTIFY_BOUND_DRIVER:
		jd_mark("probed", dev_name(ptr), 0, 0);
		break;
	case BUS_NOTIFY_DRIVER_NOT_BOUND:
		jd_mark("probe failed", dev_name(ptr), 0, 0);
		break;
	}
	return NOTIFY_DONE;
}

static struct notifier_block jd_bus_nb = { .notifier_call = jd_bus_event };

static const char *jd_rpmh_name(u32 addr)
{
	static const char * const res[] = {
		"MC0", "SH0", "SH2", "SH3", "SH4", "ACV", "MM0", "MM1", "MM2",
		"CN0", "CN1", "SN0", "SN1", "SN2", "SN3", "SN4", "SN7", "SN9",
		"SN12", "CE0", "CO0", "CO2", "CO3", "QUP0", "IP0",
		"cx.lvl", "mx.lvl", "gfx.lvl", "mss.lvl", "lcx.lvl", "lmx.lvl",
		"ddr.lvl", "xo.lvl", "qphy.lvl",
	};
	int i;

	for (i = 0; i < ARRAY_SIZE(res); i++)
		if (cmd_db_read_addr(res[i]) == addr)
			return res[i];
	return "?";
}

static void jd_print_marks(u64 from, u64 to)
{
	u32 end = atomic_read(&jd_mark_nr), i, shown = 0, total = 0;

	for (i = end > JD_MARKS ? end - JD_MARKS : 0; i != end; i++) {
		struct jd_mark *m = &jd_marks[i % JD_MARKS];
		u64 us = div_u64(m->ns, 1000);

		if (m->ns < from || m->ns > to)
			continue;
		total++;
		if (++shown > 60)
			continue;
		if (!strcmp(m->kind, "rpmh"))
			pr_emerg("  %llu us rpmh %s %s addr=0x%lx data=0x%08x x=%u y=%u\n",
				 us, m->name, jd_rpmh_name(m->a), m->a, m->b,
				 (m->b >> 14) & 0x3fff, m->b & 0x3fff);
		else if (!strcmp(m->kind, "initcall"))
			pr_emerg("  %llu us initcall %ps\n", us, (void *)m->a);
		else
			pr_emerg("  %llu us %s %s %lu\n", us, m->kind, m->name,
				 m->a);
	}
	pr_emerg("  %u events in this window\n", total);
}

static u32 jd_mem_sample(void ***cursor)
{
	void **p = *cursor;
	unsigned long flags;
	u64 t;
	int i;

	local_irq_save(flags);
	t = local_clock();
	for (i = 0; i < JD_MEM_LOADS; i++)
		p = READ_ONCE(*p);
	t = local_clock() - t;
	local_irq_restore(flags);
	*cursor = p;
	return div_u64(t, JD_MEM_LOADS);
}

static int jd_cmp_u32(const void *a, const void *b)
{
	return *(const u32 *)a < *(const u32 *)b ? -1 : 1;
}

static int jd_mem_fn(void *unused)
{
	u32 warmup[16];
	const u32 n = SZ_4M / 64;
	void *mem = (void *)__get_free_pages(GFP_KERNEL, get_order(SZ_4M));
	u32 *idx = vmalloc(array_size(n, sizeof(*idx)));
	void **cur = mem;
	bool slow = false;
	u32 nr = 0, run = 0, first = 0, edges = 0;
	u64 same = 0, edge = 0;

	if (!mem || !idx) {
		pr_warn("no memory for the latency timeline\n");
		return 0;
	}
	jd_chain(mem, idx, n);
	vfree(idx);

	for (;;) {
		u32 ns = jd_mem_sample(&cur);
		u64 now = local_clock();
		u32 b = div_u64(now, JD_TL_MS * NSEC_PER_MSEC);
		bool changed;

		if (jd_fake && div_u64(now, NSEC_PER_SEC) == jd_fake)
			ns *= 20;
		if (b < JD_TL_N) {
			jd_tl[b].sum += ns;
			jd_tl[b].n++;
			jd_tl[b].max = max(jd_tl[b].max, ns);
		}
		jd_mem_cur.sum += ns;
		jd_mem_cur.n++;
		jd_mem_cur.max = max(jd_mem_cur.max, ns);

		if (nr < ARRAY_SIZE(warmup)) {
			warmup[nr] = ns;
			if (++nr == ARRAY_SIZE(warmup)) {
				sort(warmup, nr, sizeof(u32), jd_cmp_u32, NULL);
				jd_mem_base = max(warmup[nr / 2], 1U);
				pr_info("MEM baseline %u ns per load\n",
					jd_mem_base);
			}
			same = now;
			goto sleep;
		}

		changed = slow ? ns < 2 * jd_mem_base :
			  ns > max(3 * jd_mem_base, 600U);
		if (!changed) {
			run = 0;
			same = now;
			goto sleep;
		}
		if (!run++) {
			edge = now;
			first = ns;
		}
		if (run < 4)
			goto sleep;

		slow = !slow;
		run = 0;
		if (edges++ < 24) {
			pr_emerg("MEM %s between %llu and %llu us: %u ns per load, baseline %u\n",
				 slow ? "SLOW" : "FAST", div_u64(same, 1000),
				 div_u64(edge, 1000), first, jd_mem_base);
			jd_print_marks(same - NSEC_PER_MSEC, edge);
		}
		same = local_clock();
sleep:
		if (now < 10 * NSEC_PER_SEC)
			usleep_range(2000, 2100);
		else
			msleep(20);
	}
	return 0;
}

static void jd_report_mem(void)
{
	static bool done;
	char line[160];
	int i, len = 0;

	pr_emerg("MEM latency avg=%u max=%u ns n=%u baseline=%u\n",
		 jd_mem_cur.sum / max(jd_mem_cur.n, 1U), jd_mem_cur.max,
		 jd_mem_cur.n, jd_mem_base);
	memset(&jd_mem_cur, 0, sizeof(jd_mem_cur));
	if (done || local_clock() < 4ULL * NSEC_PER_SEC)
		return;
	done = true;
	for (i = 0; i < JD_TL_N; i++) {
		if (i % 10 == 0)
			len = scnprintf(line, sizeof(line), "MEMT %4d ms avg/max:",
					i * JD_TL_MS);
		len += scnprintf(line + len, sizeof(line) - len, " %u/%u",
				 jd_tl[i].sum / max(jd_tl[i].n, 1U),
				 jd_tl[i].max);
		if (i % 10 == 9)
			pr_emerg("%s\n", line);
	}
}

static int __init jd_mem_init(void)
{
	struct task_struct *t;

	jd_marks = vzalloc(array_size(JD_MARKS, sizeof(*jd_marks)));
	if (!jd_marks)
		return -ENOMEM;
	register_trace_initcall_start(jd_tp_initcall, NULL);
	register_trace_regulator_enable(jd_tp_reg_on, NULL);
	register_trace_regulator_disable(jd_tp_reg_off, NULL);
	register_trace_clk_enable(jd_tp_clk_on, NULL);
	register_trace_clk_disable(jd_tp_clk_off, NULL);
	register_trace_clk_set_rate(jd_tp_clk_rate, NULL);
	register_trace_rpmh_send_msg(jd_tp_rpmh, NULL);
	bus_register_notifier(&platform_bus_type, &jd_bus_nb);

	t = kthread_create(jd_mem_fn, NULL, "jd_mem");
	if (IS_ERR(t))
		return PTR_ERR(t);
	kthread_bind(t, 5);
	wake_up_process(t);
	return 0;
}
core_initcall(jd_mem_init);

/* ---- report ----------------------------------------------------------- */

static u32 jd_osm_mhz(void __iomem *base, u32 idx)
{
	/* Same LUT layout as qcom-cpufreq-hw and osm-l3: 32 byte rows */
	u32 val = readl_relaxed(base + 0x110 + min_t(u32, idx, 39) * 32);

	return (val >> 30) ? (val & 0xff) * 192 / 10 : 300;
}

static void jd_report_clocks(void)
{
	static const char * const name[] = { "L3", "LITTLE", "BIG" };
	int i;

	for (i = 0; i < ARRAY_SIZE(jd_osm); i++) {
		u32 perf, vote;

		if (!jd_osm[i])
			continue;
		perf = readl_relaxed(jd_osm[i] + 0x920);
		vote = readl_relaxed(jd_osm[i] + 0x704);
		pr_emerg("OSM %s: requested idx=%u (%u MHz) current_vote=0x%x (%u MHz)\n",
			 name[i], perf, jd_osm_mhz(jd_osm[i], perf), vote,
			 (vote & 0x3ff) * 192 / 10);
	}

	for (i = 0; i < ARRAY_SIZE(jd_bench); i++) {
		reinit_completion(&jd_bench[i].done);
		complete(&jd_bench[i].go);
	}
	for (i = 0; i < ARRAY_SIZE(jd_bench); i++) {
		struct jd_bench *b = &jd_bench[i];

		if (!wait_for_completion_timeout(&b->done, 2 * HZ)) {
			pr_emerg("BENCH cpu%d: no CPU time within 2 s\n", b->cpu);
			continue;
		}
		pr_emerg("BENCH cpu%d: clock=%u MHz (avg %u) dram_ns min/avg/max=%u/%u/%u copy=%u MB/s\n",
			 b->cpu, b->mhz_max, b->mhz_avg, b->lat_min,
			 b->lat_avg, b->lat_max, b->copy_mbs);
	}
}

static void jd_report_cpus(int idx, u32 ms)
{
	int cpu, i;

	for_each_cpu(cpu, &jd_mask) {
		struct jd_cpu *c = &jd_cpus[cpu];
		struct jd_buf *b = &c->buf[idx];
		u64 irq = kcpustat_cpu(cpu).cpustat[CPUTIME_IRQ];
		u64 sirq = kcpustat_cpu(cpu).cpustat[CPUTIME_SOFTIRQ];
		u32 tot = max(b->idle + b->user + b->kern, 1U);
		u64 d[JD_NEV];

		for (i = 0; i < JD_NEV; i++) {
			d[i] = c->cnt[i] - c->prev_cnt[i];
			c->prev_cnt[i] = c->cnt[i];
		}
		pr_emerg("cpu%d idle=%u%% user=%u%% kern=%u%% irq=%llums softirq=%llums late_max=%lluus lost=%u | cyc=%lluM ins=%lluM l2refill=%lluK bus=%lluK dtlbwalk=%lluK stall=%lluM\n",
			 cpu, b->idle * 100 / tot, b->user * 100 / tot,
			 b->kern * 100 / tot,
			 div_u64(irq - c->prev_irq_ns, NSEC_PER_MSEC),
			 div_u64(sirq - c->prev_softirq_ns, NSEC_PER_MSEC),
			 div_u64(b->late_ns, 1000), b->lost,
			 div_u64(d[0], 1000000), div_u64(d[1], 1000000),
			 div_u64(d[2], 1000), div_u64(d[3], 1000),
			 div_u64(d[4], 1000), div_u64(d[5], 1000000));
		if (b->late_ns > 5 * NSEC_PER_MSEC)
			jd_print_sample("LATE", cpu, &b->late);
		c->prev_irq_ns = irq;
		c->prev_softirq_ns = sirq;
	}
}

static void jd_report_irqs(u32 ms)
{
	struct irq_desc *desc;
	u32 top[8] = { 0 }, val[8] = { 0 }, delta[NR_SOFTIRQS];
	unsigned int irq;
	int i, k, cpu;

	for_each_irq_desc(irq, desc) {
		u32 cnt, d;

		if (irq >= JD_MAX_IRQ)
			break;
		if (!desc)
			continue;
		cnt = kstat_irqs(irq);
		d = cnt - jd_prev_irq[irq];
		jd_prev_irq[irq] = cnt;
		for (i = 0; i < ARRAY_SIZE(top); i++) {
			if (d <= val[i])
				continue;
			for (k = ARRAY_SIZE(top) - 1; k > i; k--) {
				top[k] = top[k - 1];
				val[k] = val[k - 1];
			}
			top[i] = irq;
			val[i] = d;
			break;
		}
	}
	for (i = 0; i < ARRAY_SIZE(top) && val[i]; i++) {
		char name[24] = "?";
		unsigned long flags;

		desc = irq_to_desc(top[i]);
		if (!desc)
			continue;
		raw_spin_lock_irqsave(&desc->lock, flags);
		if (desc->action && desc->action->name)
			strscpy(name, desc->action->name, sizeof(name));
		raw_spin_unlock_irqrestore(&desc->lock, flags);
		pr_emerg("IRQ %u hw=%lu %s: %u (%u/s)\n", top[i],
			 desc->irq_data.hwirq, name, val[i],
			 (u32)div_u64((u64)val[i] * 1000, ms));
	}

	for (i = 0; i < NR_SOFTIRQS; i++) {
		u32 sum = 0;

		for_each_cpu(cpu, &jd_mask)
			sum += kstat_softirqs_cpu(i, cpu);
		delta[i] = sum - jd_prev_softirq[i];
		jd_prev_softirq[i] = sum;
	}
	pr_emerg("SOFTIRQ timer=%u net_rx=%u block=%u tasklet=%u sched=%u hrtimer=%u rcu=%u\n",
		 delta[TIMER_SOFTIRQ], delta[NET_RX_SOFTIRQ],
		 delta[BLOCK_SOFTIRQ], delta[TASKLET_SOFTIRQ],
		 delta[SCHED_SOFTIRQ], delta[HRTIMER_SOFTIRQ],
		 delta[RCU_SOFTIRQ]);
}

static void jd_report_misc(void)
{
	u64 now = ktime_get_ns();
	u64 gp = READ_ONCE(jd_gp_start), ex = READ_ONCE(jd_exp_start);
	int i;

	pr_emerg("WAKE 1ms sleep overshoot avg=%lluus max=%uus n=%u\n",
		 div_u64(jd_wake_sum_us, max(jd_wake_n, 1U)), jd_wake_max_us,
		 jd_wake_n);
	jd_wake_n = jd_wake_max_us = 0;
	jd_wake_sum_us = 0;

	pr_emerg("RCU gp last=%uus max=%uus n=%u pending=%llums | expedited last=%uus max=%uus n=%u pending=%llums\n",
		 jd_gp_last_us, jd_gp_max_us, jd_gp_n,
		 gp ? div_u64(now - gp, NSEC_PER_MSEC) : 0,
		 jd_exp_last_us, jd_exp_max_us, jd_exp_n,
		 ex ? div_u64(now - ex, NSEC_PER_MSEC) : 0);
	jd_gp_n = jd_gp_max_us = jd_exp_n = jd_exp_max_us = 0;

	all_vm_events(jd_vm);
#define JD_VM(x) (jd_vm[x] - jd_prev_vm[x])
	pr_emerg("VM faults=%lu major=%lu pgpgin=%luK pgpgout=%luK free=%luM file=%luM\n",
		 JD_VM(PGFAULT), JD_VM(PGMAJFAULT), JD_VM(PGPGIN),
		 JD_VM(PGPGOUT),
		 global_zone_page_state(NR_FREE_PAGES) >> (20 - PAGE_SHIFT),
		 global_node_page_state(NR_FILE_PAGES) >> (20 - PAGE_SHIFT));
#undef JD_VM
	for (i = 0; i < NR_VM_EVENT_ITEMS; i++)
		jd_prev_vm[i] = jd_vm[i];
}

static bool jd_report_tasks(void)
{
	static const char * const names[] = {
		"init", "vold", "keymaster", "keystore", "qseecom",
		"surfaceflinger", "composer", "allocator", "bootanim",
		"system_server", "zygote", "RenderEngine",
	};
	struct task_struct *p, *t;
	bool alive = false;
	int stacks = 0, i;

	rcu_read_lock();
	for_each_process_thread(p, t) {
		bool named = false;

		if (thread_group_leader(t) && strstr(t->comm, "system_server"))
			alive = true;
		for (i = 0; i < ARRAY_SIZE(names); i++)
			if (strstr(t->comm, names[i]))
				named = true;
		if (named && thread_group_leader(t))
			pr_emerg("PROC %s/%d state=%ld exit=%d threads=%d\n",
				 t->comm, t->pid, t->state, t->exit_state,
				 get_nr_threads(t));
		/* Blocked in the kernel, or a graphics thread: show where */
		if ((t->state == TASK_UNINTERRUPTIBLE ||
		     strstr(t->comm, "surfaceflinger") ||
		     strstr(t->comm, "composer") ||
		     strstr(t->comm, "RenderEngine")) && stacks < 16) {
			stacks++;
			pr_emerg("BLOCKED %s/%d state=%ld\n", t->comm, t->pid,
				 t->state);
			show_stack(t, NULL, KERN_EMERG);
		}
	}
	rcu_read_unlock();
	return alive;
}

static bool jd_round(int n)
{
	int idx = jd_active, cpu;
	u64 now = ktime_get_ns();
	u32 ms = max_t(u32, div_u64(now - jd_prev_ns, NSEC_PER_MSEC), 1);
	bool alive;

	jd_prev_ns = now;
	WRITE_ONCE(jd_active, !idx);
	msleep(20);	/* let running callbacks leave the old buffer */

	pr_emerg("=== BOOT_DIAG #%d interval=%u ms ===\n", n, ms);
	jd_report_cpus(idx, ms);
	jd_cpu_now(ktime_get_ns());
	jd_report_clocks();
	jd_report_mem();
	jd_report_misc();
	jd_report_irqs(ms);
	jd_profile(idx, 10, 10, 12);
	for_each_cpu(cpu, &jd_mask) {
		struct jd_buf *b = &jd_cpus[cpu].buf[idx];

		b->nr = b->lost = b->idle = b->user = b->kern = 0;
		b->late_ns = 0;
	}
	qseecom_diag_dump();
	ion_compat_diag_dump();
	alive = jd_report_tasks();
	pr_emerg("=== BOOT_DIAG #%d end, report took %llu ms ===\n", n,
		 div_u64(ktime_get_ns() - now, NSEC_PER_MSEC));
	return alive;
}

/*
 * Holding the power key resets the phone in hardware. Make that a warm reset,
 * which keeps the RAM with the log, and let the bootloader start the recovery
 * after any reset. Stock uses a hard reset (type 7) for this key. The same for
 * a reset by the kernel or the firmware, which drops PS_HOLD: a hard reset
 * damaged the log of build 40 beyond repair.
 */
static struct regmap *jd_pmic;

/* What the PMIC does when PS_HOLD drops: 1 warm reset, 4 shutdown */
static void jd_ps_hold_type(unsigned int type)
{
	if (!jd_pmic)
		return;
	regmap_update_bits(jd_pmic, 0x85b, BIT(7), 0);
	usleep_range(600, 800);
	regmap_update_bits(jd_pmic, 0x85a, 0x0f, type);
	regmap_update_bits(jd_pmic, 0x85b, BIT(7), BIT(7));
}

static void jd_setup_reset(void)
{
	static const struct { u16 reg; u8 mask, val; } regs[] = {
		{ 0x843, BIT(7), 0 },		/* KPDPWR S2 reset off */
		{ 0x840, 0x0f, 13 },		/* S1 timer 4480 ms */
		{ 0x841, 0x07, 7 },		/* S2 timer 2000 ms */
		{ 0x842, 0x0f, 1 },		/* warm reset */
		{ 0x843, BIT(7), BIT(7) },	/* KPDPWR S2 reset on */
		{ 0x85b, BIT(7), 0 },		/* PS_HOLD reset off */
		{ 0x85a, 0x0f, 1 },		/* warm reset */
		{ 0x85b, BIT(7), BIT(7) },	/* PS_HOLD reset on */
		{ 0x88f, 0xfe, 1 << 1 },	/* restart reason: recovery */
	};
	struct device_node *np;

	for_each_compatible_node(np, NULL, "qcom,pm8998-pon") {
		struct platform_device *pdev;
		struct regmap *map = NULL;
		unsigned int old[ARRAY_SIZE(regs)] = { }, val;
		int i, ret = 0;
		u32 sid;

		if (of_property_read_u32(np->parent, "reg", &sid) || sid)
			continue;
		pdev = of_find_device_by_node(np);
		if (pdev)
			map = dev_get_regmap(pdev->dev.parent, NULL);
		if (!map) {
			pr_emerg("RESET no access to the PMIC\n");
			continue;
		}
		jd_pmic = map;
		for (i = 0; i < ARRAY_SIZE(regs) && !ret; i++) {
			ret = regmap_read(map, regs[i].reg, &old[i]);
			if (!ret)
				ret = regmap_update_bits(map, regs[i].reg,
						regs[i].mask, regs[i].val);
			usleep_range(600, 800);	/* 10 cycles of the sleep clock */
			val = 0;
			regmap_read(map, regs[i].reg, &val);
			pr_emerg("RESET reg 0x%x: 0x%02x -> 0x%02x (%d)\n",
				 regs[i].reg, old[i], val, ret);
		}
	}
}

/* joyeuse_boot_diag.hang_test=1: check that a stuck CPU is found */
static bool jd_hang_test;
module_param_named(hang_test, jd_hang_test, bool, 0);

/* joyeuse_boot_diag.oops_test=1: check that a kernel crash gets to the flash */
static bool jd_oops_test;
module_param_named(oops_test, jd_oops_test, bool, 0);

static int jd_oops_fn(void *unused)
{
	msleep(8 * MSEC_PER_SEC);
	return READ_ONCE(*(int *)0x7125);
}

static void jd_hang(void *unused)
{
	for (;;)
		cpu_relax();
}

static int jd_main_fn(void *unused)
{
	bool alive = false;
	int i;

	jd_setup_reset();
	if (jd_hang_test)
		smp_call_function_single(1, jd_hang, NULL, 0);
	if (jd_oops_test)
		kthread_run(jd_oops_fn, NULL, "jd_oops");

	for (i = 0; i < ARRAY_SIZE(jd_times); i++) {
		s64 left = (s64)jd_times[i] * NSEC_PER_SEC - ktime_get_ns();

		if (left > 0)
			msleep(div_u64(left, NSEC_PER_MSEC) + 1);
		alive = jd_round(i + 1);
	}
	if (!alive) {
		pr_emerg("no system_server, panicking to save this log\n");
		jd_end("BOOT_DIAG_NO_SYSTEM_SERVER");
	}
	pr_emerg("system_server is alive\n");
	for (;;) {
		msleep(40 * MSEC_PER_SEC);
		jd_round(++i);
	}
	return 0;
}

static int jd_panic(struct notifier_block *nb, unsigned long ev, void *ptr)
{
	if (!jd_ready)
		return NOTIFY_DONE;
	jd_ready = false;
	pr_emerg("=== BOOT_DIAG at panic ===\n");
	jd_cpu_now(ktime_get_ns());
	jd_profile(jd_active, 20, 30, 12);
	return NOTIFY_DONE;
}

static struct notifier_block jd_panic_nb = {
	.notifier_call = jd_panic,
	.priority = INT_MAX,
};

/* ---- crashes in user space ---------------------------------------------- */

/*
 * logcat does not reach pstore on user builds. Print where a process crashed
 * with file offsets, which can be resolved against the libraries afterwards.
 */
static void jd_user_frame(int n, unsigned long addr)
{
	struct vm_area_struct *vma = find_vma(current->mm, addr);

	if (vma && vma->vm_start <= addr && vma->vm_file)
		pr_emerg("  #%02d %pD+0x%lx\n", n, vma->vm_file,
			 addr - vma->vm_start + (vma->vm_pgoff << PAGE_SHIFT));
	else
		pr_emerg("  #%02d 0x%lx\n", n, addr);
}

/* Called with siglock held and interrupts off: no sleeping, no page faults */
static void jd_tp_signal(void *data, int sig, struct kernel_siginfo *info,
			 struct k_sigaction *ka)
{
	static struct { pid_t tgid; int count; } seen[64];
	static atomic_t left = ATOMIC_INIT(80);
	struct pt_regs *regs = current_pt_regs();
	unsigned long fp, frame[2];
	int i, n;

	if (sig != SIGSEGV && sig != SIGABRT && sig != SIGBUS &&
	    sig != SIGILL && sig != SIGSYS && sig != SIGTRAP)
		return;
	if (!current->mm || ka->sa.sa_handler == SIG_IGN)
		return;

	i = current->tgid % ARRAY_SIZE(seen);
	if (seen[i].tgid != current->tgid) {
		seen[i].tgid = current->tgid;
		seen[i].count = 0;
	}
	if (++seen[i].count > 3 || atomic_dec_if_positive(&left) < 0)
		return;

	pr_emerg("CRASH %s/%d (process %s/%d) signal %d code %d addr 0x%lx\n",
		 current->comm, current->pid, current->group_leader->comm,
		 current->tgid, sig, info->si_code,
		 sig == SIGABRT ? 0UL : (unsigned long)info->si_addr);

	if (!mmap_read_trylock(current->mm)) {
		pr_emerg("  pc 0x%llx lr 0x%llx\n", regs->pc, regs->regs[30]);
		return;
	}
	jd_user_frame(0, regs->pc);
	if (compat_user_mode(regs)) {
		jd_user_frame(1, regs->compat_lr);
		goto out;
	}
	jd_user_frame(1, regs->regs[30]);

	fp = regs->regs[29];
	for (n = 2; n < 14; n++) {
		unsigned long left_bytes;

		if (!fp || (fp & 7) || !access_ok((void __user *)fp, 16))
			break;
		pagefault_disable();
		left_bytes = __copy_from_user_inatomic(frame,
					(void __user *)fp, sizeof(frame));
		pagefault_enable();
		if (left_bytes || !frame[1])
			break;
		jd_user_frame(n, frame[1]);
		if (frame[0] <= fp)
			break;
		fp = frame[0];
	}
out:
	mmap_read_unlock(current->mm);
}

/* ---- Android log ------------------------------------------------------- */

#define JD_LOG_MAIN	0
#define JD_LOG_SYSTEM	3
#define JD_LOG_CRASH	4
#define JD_LOG_DEBUG	3
#define JD_LOG_INFO	4
#define JD_LOG_WARN	5
#define JD_LOG_ERROR	6

void jdiag_unix_dgram(struct dentry *dest, const u8 *data, size_t len);

/*
 * Copy important messages for logd (sent to /dev/socket/logdw) to the kernel
 * log: everything in the crash buffer, errors of all processes, and more from
 * the graphics stack. Layout: u8 buffer, u16 tid, u32 sec, u32 nsec,
 * u8 priority, "tag\0", "message\0".
 */
void jdiag_unix_dgram(struct dentry *dest, const u8 *data, size_t len)
{
	static const char * const graphics[] = {
		"surfaceflinger", "composer", "bootanim", "allocator",
	};
	static struct { pid_t tgid; int count; } seen[256];
	static u32 recent[1024];
	static atomic_t left = ATOMIC_INIT(9000);
	/* being debugged: all messages from DEBUG on, by tag */
	static const char * const wanted[] = {
		"audio_hw", "msm8974_platform", "audio_route", "ACDB", "smart",
		"spkr", "AudioFlinger", "vold", "StorageManagerS", "StorageSession",
		"StorageUserConn", "FuseDaemon", "ExternalStorageS", "ibrator",
	};
	const char *tag, *msg, *end = (const char *)data + len;
	char comm[TASK_COMM_LEN];
	int i, lines, limit = 80, min_prio = JD_LOG_ERROR;
	u8 buf, prio;
	u32 hash;

	if (len < 15 || strcmp(dest->d_name.name, "logdw"))
		return;
	buf = data[0];
	prio = data[11];
	if (buf != JD_LOG_MAIN && buf != JD_LOG_SYSTEM && buf != JD_LOG_CRASH)
		return;

	get_task_comm(comm, current->group_leader);
	for (i = 0; i < ARRAY_SIZE(graphics); i++) {
		if (strstr(comm, graphics[i])) {
			min_prio = JD_LOG_INFO;
			limit = 400;
		}
	}
	if (buf == JD_LOG_CRASH) {
		min_prio = 0;
		limit = 150;
	}
	tag = (const char *)data + 12;
	msg = memchr(tag, 0, end - tag);
	if (!msg++ || msg >= end)
		return;

	for (i = 0; i < ARRAY_SIZE(wanted); i++) {
		if (strstr(tag, wanted[i])) {
			min_prio = JD_LOG_DEBUG;
			limit = 2000;
			break;
		}
	}
	if (prio < min_prio)
		return;

	/* Services that wait for something repeat the same line for ever */
	hash = crc32(current->tgid, tag, end - tag);
	i = hash % ARRAY_SIZE(recent);
	if (READ_ONCE(recent[i]) == hash)
		return;
	WRITE_ONCE(recent[i], hash);

	i = current->tgid % ARRAY_SIZE(seen);
	if (seen[i].tgid != current->tgid) {
		seen[i].tgid = current->tgid;
		seen[i].count = 0;
	}

	for (lines = 0; msg < end && *msg && lines < 40; lines++) {
		const char *nl = msg;

		while (nl < end && *nl && *nl != '\n')
			nl++;
		if (nl > msg) {
			if (++seen[i].count > limit ||
			    atomic_dec_if_positive(&left) < 0)
				return;
			pr_info("LOG %c %s/%d %.32s: %.*s\n",
				"??VDIWEFS"[min_t(u8, prio, 8)], comm,
				current->tgid, tag,
				(int)min_t(long, nl - msg, 400), msg);
		}
		msg = nl + 1;
	}
}

/* ---- log on the flash --------------------------------------------------- */

/*
 * The logdump partition is meant for logs and is not used by the ROM. It gets
 * a slot of 4 MB for each of the last 16 boots: a page with a text header, then
 * the log. Nothing is written if the partition holds anything else.
 */
#define JD_DISK		"PARTLABEL=logdump"
#define JD_SLOTS	16
#define JD_SLOT_SIZE	SZ_4M
#define JD_LOG_MAX	(JD_SLOT_SIZE - PAGE_SIZE)
#define JD_MAGIC	"JDIAGLOG "

static struct block_device *jd_bdev;
static char *jd_disk_log, *jd_disk_page;
static size_t jd_disk_len, jd_disk_done;
static loff_t jd_disk_slot;
static u32 jd_disk_seq;
static DEFINE_MUTEX(jd_disk_lock);

/* Pages of a vmalloc buffer, straight to the device */
static int jd_disk_io(int op, loff_t pos, void *buf, size_t len)
{
	while (len) {
		struct bio *bio = bio_alloc(GFP_KERNEL, 32);
		int i, n = min_t(size_t, DIV_ROUND_UP(len, PAGE_SIZE), 32), ret;

		bio_set_dev(bio, jd_bdev);
		bio->bi_iter.bi_sector = pos >> SECTOR_SHIFT;
		bio->bi_opf = op;
		for (i = 0; i < n; i++)
			__bio_add_page(bio, vmalloc_to_page(buf + i * PAGE_SIZE),
				       PAGE_SIZE, 0);
		ret = submit_bio_wait(bio);
		bio_put(bio);
		if (ret)
			return ret;
		pos += n * PAGE_SIZE;
		buf += n * PAGE_SIZE;
		len -= min_t(size_t, len, n * PAGE_SIZE);
	}
	return 0;
}

/* 1: ready, 0: not there yet, negative: not usable */
static int jd_disk_open(void)
{
	dev_t dev = name_to_dev_t(JD_DISK);
	u32 seq, best = 0;
	int i, slot = 0, ret;
	loff_t pos;

	if (!dev)
		return 0;
	jd_bdev = blkdev_get_by_dev(dev, FMODE_READ | FMODE_WRITE, NULL);
	if (IS_ERR(jd_bdev))
		return PTR_ERR(jd_bdev);
	if (i_size_read(jd_bdev->bd_inode) < (loff_t)JD_SLOTS * JD_SLOT_SIZE)
		return -ENOSPC;

	/* The slot after the newest one */
	for (i = 0; i < JD_SLOTS; i++) {
		ret = jd_disk_io(REQ_OP_READ, (loff_t)i * JD_SLOT_SIZE,
				 jd_disk_page, PAGE_SIZE);
		if (ret)
			return ret;
		if (!memchr_inv(jd_disk_page, 0, PAGE_SIZE))
			continue;
		if (strncmp(jd_disk_page, JD_MAGIC, strlen(JD_MAGIC)) ||
		    sscanf(jd_disk_page + strlen(JD_MAGIC), "seq=%u", &seq) != 1)
			return -EEXIST;
		if (seq > best) {
			best = seq;
			slot = (i + 1) % JD_SLOTS;
		}
	}

	/* First use: the whole area must be empty */
	if (!best) {
		size_t chunk = 32 * PAGE_SIZE;
		void *buf = vmalloc(chunk);

		if (!buf)
			return -ENOMEM;
		for (pos = 0; pos < (loff_t)JD_SLOTS * JD_SLOT_SIZE; pos += chunk) {
			ret = jd_disk_io(REQ_OP_READ, pos, buf, chunk);
			if (!ret && memchr_inv(buf, 0, chunk))
				ret = -EEXIST;
			if (ret)
				break;
		}
		vfree(buf);
		if (ret)
			return ret;
	}
	jd_disk_slot = (loff_t)slot * JD_SLOT_SIZE;
	jd_disk_seq = best + 1;
	return 1;
}

/* Bring the log on the flash up to date. Must be able to sleep. */
static int jd_disk_flush(void)
{
	static struct kmsg_dumper iter = { .active = true };
	static char line[2048];
	static int state;
	size_t len, from;
	int ret = 0;

	if (!jd_disk_log)
		return -ENOMEM;
	mutex_lock(&jd_disk_lock);
	while (kmsg_dump_get_line(&iter, true, line, sizeof(line), &len)) {
		len = min_t(size_t, len, JD_LOG_MAX - jd_disk_len);
		memcpy(jd_disk_log + jd_disk_len, line, len);
		jd_disk_len += len;
	}

	if (!state) {
		state = jd_disk_open();
		if (state)
			pr_emerg("log on the flash: %s %d, slot %lld, boot %u\n",
				 state > 0 ? "on" : "OFF, error", state,
				 jd_disk_slot / JD_SLOT_SIZE, jd_disk_seq);
	}
	if (state > 0 && jd_disk_done != jd_disk_len) {
		from = round_down(jd_disk_done, PAGE_SIZE);
		ret = jd_disk_io(REQ_OP_WRITE | REQ_SYNC,
				 jd_disk_slot + PAGE_SIZE + from,
				 jd_disk_log + from, jd_disk_len - from);
		if (!ret) {
			memset(jd_disk_page, 0, PAGE_SIZE);
			scnprintf(jd_disk_page, PAGE_SIZE,
				  JD_MAGIC "seq=%u len=%zu build=%s\n",
				  jd_disk_seq, jd_disk_len,
				  init_utsname()->version);
			ret = jd_disk_io(REQ_OP_WRITE | REQ_SYNC | REQ_PREFLUSH |
					 REQ_FUA, jd_disk_slot, jd_disk_page,
					 PAGE_SIZE);
		}
		if (ret)
			state = ret;	/* do not touch a failing device again */
		else
			jd_disk_done = jd_disk_len;
	}
	mutex_unlock(&jd_disk_lock);
	return ret;
}

static int jd_disk_fn(void *unused)
{
	for (;;) {
		jd_disk_flush();
		msleep(250);
	}
	return 0;
}

/* init or an app asked for a restart: say who, and save the log before it */
static int jd_reboot(struct notifier_block *nb, unsigned long ev, void *cmd)
{
	pr_emerg("RESTART requested by %s/%d, event %lu, command '%s'\n",
		 current->comm, current->pid, ev, cmd ? (char *)cmd : "");
	/*
	 * Only a crash goes to the recovery. For the other targets the power-on
	 * driver has already set the reason. Android passes "userrequested" and
	 * the like for a normal restart.
	 */
	if (jd_pmic && (!cmd || (!strstr(cmd, "recovery") &&
				 !strstr(cmd, "bootloader") &&
				 !strstr(cmd, "fastboot"))))
		regmap_update_bits(jd_pmic, 0x88f, 0xfe, 0);
	if (ev != SYS_RESTART)
		jd_ps_hold_type(4);
	jd_disk_flush();
	return NOTIFY_DONE;
}

static struct notifier_block jd_reboot_nb = {
	.notifier_call = jd_reboot,
	.priority = INT_MIN,
};

/* The crashed thread dies, the others get the report to the flash */
static int jd_die(struct notifier_block *nb, unsigned long ev, void *data)
{
	if (ev == DIE_OOPS)
		jd_end("BOOT_DIAG_AFTER_OOPS");
	return NOTIFY_DONE;
}

static struct notifier_block jd_die_nb = {
	.notifier_call = jd_die,
};

static void __init jd_disk_init(void)
{
	jd_disk_log = vzalloc(JD_LOG_MAX);
	jd_disk_page = vzalloc(PAGE_SIZE);
	if (!jd_disk_log || !jd_disk_page) {
		vfree(jd_disk_log);
		jd_disk_log = NULL;
		return;
	}
	panic_on_oops = 0;
	register_die_notifier(&jd_die_nb);
	register_reboot_notifier(&jd_reboot_nb);
	kthread_run(jd_disk_fn, NULL, "jd_disk");
}

/* ---- init --------------------------------------------------------------- */

static void __init jd_init_events(int cpu)
{
	int i;

	for (i = 0; i < JD_NEV; i++) {
		struct perf_event_attr attr = {
			.type = jd_events[i].type,
			.config = jd_events[i].config,
			.size = sizeof(attr),
			.pinned = 1,
		};
		struct perf_event *ev;

		ev = perf_event_create_kernel_counter(&attr, cpu, NULL, NULL,
						      NULL);
		if (IS_ERR(ev)) {
			pr_warn("cpu%d event %d: %ld\n", cpu, i, PTR_ERR(ev));
			continue;
		}
		jd_cpus[cpu].ev[i] = ev;
	}
}

/*
 * joyeuse_boot_diag.quiet=1: only copy the Android log and user space crashes.
 * For the emulator, where time runs too slowly for the profiler and its limits.
 */
static bool jd_quiet;
module_param_named(quiet, jd_quiet, bool, 0);

static int __init jd_init(void)
{
	size_t bytes = array_size(JD_HASH_SIZE, sizeof(struct jd_ent));
	struct task_struct *main;
	struct device_node *np;
	int cpu, i;

	if (jd_quiet) {
		register_trace_signal_deliver(jd_tp_signal, NULL);
		return 0;
	}

	jd_cpus = kcalloc(nr_cpu_ids, sizeof(*jd_cpus), GFP_KERNEL);
	jd_pcs = vzalloc(bytes);
	jd_funcs = vzalloc(bytes);
	jd_stacks = vzalloc(bytes);
	jd_tasks = vzalloc(bytes);
	jd_prev_irq = vzalloc(array_size(JD_MAX_IRQ, sizeof(u32)));
	jd_vm = vzalloc(array_size(NR_VM_EVENT_ITEMS, sizeof(long)));
	jd_prev_vm = vzalloc(array_size(NR_VM_EVENT_ITEMS, sizeof(long)));
	if (!jd_cpus || !jd_pcs || !jd_funcs || !jd_stacks || !jd_tasks ||
	    !jd_prev_irq || !jd_vm || !jd_prev_vm)
		return -ENOMEM;	/* debug aid only: boot continues without it */

	/* smp_send_stop() marks CPUs offline before the panic report runs */
	cpumask_copy(&jd_mask, cpu_online_mask);
	for_each_cpu(cpu, &jd_mask) {
		for (i = 0; i < 2; i++) {
			struct jd_buf *b = &jd_cpus[cpu].buf[i];

			b->s = vzalloc(array_size(JD_RING, sizeof(*b->s)));
			if (!b->s)
				return -ENOMEM;
		}
		jd_init_events(cpu);
	}

	np = of_find_compatible_node(NULL, NULL, "qcom,sc7180-osm-l3");
	if (np)
		jd_osm[0] = of_iomap(np, 0);
	of_node_put(np);
	np = of_find_compatible_node(NULL, NULL, "qcom,cpufreq-hw");
	if (np) {
		jd_osm[1] = of_iomap(np, 0);
		jd_osm[2] = of_iomap(np, 1);
	}
	of_node_put(np);

	for (i = 0; i < ARRAY_SIZE(jd_bench); i++)
		if (jd_bench_init(&jd_bench[i]))
			pr_warn("bench thread %d failed\n", i);

	cpumask_copy(&jd_watch, &jd_mask);
	jd_live_on = jdiag_ramoops_start(init_utsname()->version);
	pr_emerg("live log in pstore: %s\n", jd_live_on ? "on" :
		 "off, no storage or a panic report of this build is kept");
	on_each_cpu(jd_start_cpu, NULL, 1);
	jd_ready = true;
	atomic_notifier_chain_register(&panic_notifier_list, &jd_panic_nb);

	register_trace_signal_deliver(jd_tp_signal, NULL);
	jd_disk_init();
	/* Suspend has not been tested on this phone yet */
	__pm_stay_awake(wakeup_source_register(NULL, "jdiag"));
	kthread_run(jd_wake_fn, NULL, "jd_wake");
	kthread_run(jd_rcu_fn, NULL, "jd_rcu");
	main = kthread_create(jd_main_fn, NULL, "jd_main");
	if (IS_ERR(main))
		return PTR_ERR(main);
	/* Must still get CPU time when a spinning thread hogs a core */
	sched_set_fifo_low(main);
	wake_up_process(main);
	pr_info("boot diagnostics started\n");
	return 0;
}
late_initcall_sync(jd_init);
