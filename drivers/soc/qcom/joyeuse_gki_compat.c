// SPDX-License-Identifier: GPL-2.0-only
/*
 * Minimal GKI 5.10 ABI symbol stubs required by prebuilt android12-5.10
 * modules (e.g. paradise-loader.sh). All static keys default to the
 * disabled/no-op state so runtime overhead is zero.
 */
#include <linux/export.h>
#include <linux/jump_label.h>
#include <linux/mm_types.h>

DEFINE_STATIC_KEY_FALSE(kasan_flag_enabled);
EXPORT_SYMBOL(kasan_flag_enabled);

DEFINE_STATIC_KEY_FALSE(page_pinner_inited);
EXPORT_SYMBOL(page_pinner_inited);

DEFINE_STATIC_KEY_TRUE(failure_tracking);
EXPORT_SYMBOL(failure_tracking);

void __page_pinner_migration_failed(struct page *page)
{
}
EXPORT_SYMBOL(__page_pinner_migration_failed);
