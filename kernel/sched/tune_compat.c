// SPDX-License-Identifier: GPL-2.0
/*
 * Minimal Android schedtune cgroup v1 compatibility controller for Linux 5.10.
 * Allows unmodified legacy vendor /vendor/etc/cgroups.json (which mounts
 * -t cgroup -o schedtune) to complete SetupCgroups cleanly on 5.10+ kernels.
 */

#include <linux/cgroup.h>
#include <linux/slab.h>
#include <linux/types.h>

struct schedtune_compat {
	struct cgroup_subsys_state css;
	s64 boost;
	u64 prefer_idle;
	u64 colocate;
	u64 sched_boost_no_override;
	u64 sched_boost_enabled;
};

static struct schedtune_compat root_schedtune;

static inline struct schedtune_compat *css_st(struct cgroup_subsys_state *css)
{
	return css ? container_of(css, struct schedtune_compat, css) : NULL;
}

static struct cgroup_subsys_state *
schedtune_css_alloc(struct cgroup_subsys_state *parent_css)
{
	struct schedtune_compat *st;

	if (!parent_css)
		return &root_schedtune.css;

	st = kzalloc(sizeof(*st), GFP_KERNEL);
	if (!st)
		return ERR_PTR(-ENOMEM);

	return &st->css;
}

static void schedtune_css_free(struct cgroup_subsys_state *css)
{
	struct schedtune_compat *st = css_st(css);

	if (st && st != &root_schedtune)
		kfree(st);
}

static s64 boost_read(struct cgroup_subsys_state *css, struct cftype *cft)
{
	return css_st(css)->boost;
}

static int boost_write(struct cgroup_subsys_state *css, struct cftype *cft,
		       s64 boost)
{
	if (boost < -100 || boost > 100)
		return -EINVAL;
	css_st(css)->boost = boost;
	return 0;
}

static u64 prefer_idle_read(struct cgroup_subsys_state *css, struct cftype *cft)
{
	return css_st(css)->prefer_idle;
}

static int prefer_idle_write(struct cgroup_subsys_state *css, struct cftype *cft,
			     u64 val)
{
	css_st(css)->prefer_idle = !!val;
	return 0;
}

static u64 colocate_read(struct cgroup_subsys_state *css, struct cftype *cft)
{
	return css_st(css)->colocate;
}

static int colocate_write(struct cgroup_subsys_state *css, struct cftype *cft,
			  u64 val)
{
	css_st(css)->colocate = !!val;
	return 0;
}

static u64 sched_boost_no_override_read(struct cgroup_subsys_state *css,
					struct cftype *cft)
{
	return css_st(css)->sched_boost_no_override;
}

static int sched_boost_no_override_write(struct cgroup_subsys_state *css,
					 struct cftype *cft, u64 val)
{
	css_st(css)->sched_boost_no_override = !!val;
	return 0;
}

static u64 sched_boost_enabled_read(struct cgroup_subsys_state *css,
				    struct cftype *cft)
{
	return css_st(css)->sched_boost_enabled;
}

static int sched_boost_enabled_write(struct cgroup_subsys_state *css,
				     struct cftype *cft, u64 val)
{
	css_st(css)->sched_boost_enabled = !!val;
	return 0;
}

static struct cftype schedtune_files[] = {
	{
		.name = "boost",
		.read_s64 = boost_read,
		.write_s64 = boost_write,
	},
	{
		.name = "prefer_idle",
		.read_u64 = prefer_idle_read,
		.write_u64 = prefer_idle_write,
	},
	{
		.name = "colocate",
		.read_u64 = colocate_read,
		.write_u64 = colocate_write,
	},
	{
		.name = "sched_boost_no_override",
		.read_u64 = sched_boost_no_override_read,
		.write_u64 = sched_boost_no_override_write,
	},
	{
		.name = "sched_boost_enabled",
		.read_u64 = sched_boost_enabled_read,
		.write_u64 = sched_boost_enabled_write,
	},
	{ }
};

struct cgroup_subsys schedtune_cgrp_subsys = {
	.css_alloc	= schedtune_css_alloc,
	.css_free	= schedtune_css_free,
	.legacy_cftypes	= schedtune_files,
	.early_init	= false,
};
