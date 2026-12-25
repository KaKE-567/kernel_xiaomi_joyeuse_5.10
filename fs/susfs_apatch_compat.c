// SPDX-License-Identifier: GPL-2.0
/*
 * Standalone SuSFS v2.4.0 <-> APatch (KernelPatch) compatibility layer.
 * Allows full SuSFS kernel-space hiding and ksu_susfs CLI/module control
 * via sys_reboot(0xDEADBEEF, 0xFAFAFAFA, cmd, arg) when using APatch
 * without KernelSU compiled in.
 */

#include <linux/cred.h>
#include <linux/init.h>
#include <linux/jump_label.h>
#include <linux/kernel.h>
#include <linux/sched.h>
#include <linux/sched/task.h>
#include <linux/security.h>
#include <linux/string.h>
#include <linux/susfs.h>
#include <linux/types.h>
#include <linux/uaccess.h>
#include <linux/uidgid.h>

#define KSU_INSTALL_MAGIC1 0xDEADBEEF

struct filename;
struct user_arg_ptr;

struct cred *ksu_cred __read_mostly;
EXPORT_SYMBOL_GPL(ksu_cred);

u32 susfs_ksu_sid __read_mostly;
u32 susfs_priv_app_sid __read_mostly;
bool ksu_selinux_hide_enabled __read_mostly;
bool ksu_selinux_hide_running __read_mostly;

struct page *fake_status __read_mostly;
DEFINE_STATIC_KEY_FALSE(fake_status_initialize_key);

DEFINE_STATIC_KEY_TRUE(ksu_su_compat_enabled);
DEFINE_STATIC_KEY_TRUE(ksu_is_init_rc_hook_enabled);
DEFINE_STATIC_KEY_TRUE(ksu_is_input_hook_enabled);

void initialize_fake_status(void)
{
}

/*
 * True only for processes of the root manager: APatch runs its daemon and every
 * "su" session in u:r:magisk:s0, KernelSU in u:r:ksu:s0 or u:r:su:s0. uid 0
 * alone is not enough: init, vold and apexd are uid 0 too, and everything they
 * mount (/proc, /sys, /dev, /data) would be hidden from the applications.
 */
bool susfs_is_current_ksu_domain(void)
{
	static const char * const domain[] = { "u:r:magisk:", "u:r:ksu:", "u:r:su:" };
	bool match = false;
	char *ctx;
	u32 sid, len;
	int i;

	if (current_uid().val != 0 || test_thread_flag(TIF_PROC_NO_SU))
		return false;

	/* SuSFS does its own work in kernel threads; pid 1 only mounts the root */
	if (current->flags & PF_KTHREAD)
		return system_state == SYSTEM_RUNNING && !is_global_init(current);

	security_task_getsecid(current, &sid);
	if (!sid)
		return false;
	if (sid == READ_ONCE(susfs_ksu_sid))
		return true;
	if (security_secid_to_secctx(sid, &ctx, &len))
		return false;
	for (i = 0; i < ARRAY_SIZE(domain) && !match; i++)
		match = len > strlen(domain[i]) &&
			!strncmp(ctx, domain[i], strlen(domain[i]));
	security_release_secctx(ctx, len);
	if (match)
		WRITE_ONCE(susfs_ksu_sid, sid);
	return match;
}

void setup_selinux(const char *domain, struct cred *cred)
{
	(void)domain;
	(void)cred;
}

bool __ksu_is_allow_uid_for_current(uid_t uid)
{
	(void)uid;
	return false;
}

int ksu_handle_execveat(int *fd, struct filename **filename_ptr, void *argv,
			void *envp, int *flags)
{
	return 1;
}

int ksu_handle_execveat_sucompat(int *fd, struct filename **filename_ptr,
				 void *argv, void *envp, int *flags)
{
	return 1;
}

int ksu_handle_post_execveat_sucompat(int *fd, struct filename **filename_ptr,
				      void *argv, void *envp, int *flags,
				      int *retval)
{
	return 0;
}

int ksu_setup_preinit_file(struct filename **filename_ptr,
			   struct user_arg_ptr *argv_user)
{
	return -1;
}

int ksu_preinit_handle_post_execveat(int *fd, struct filename **filename_ptr,
				     void *argv_user, void *envp_user,
				     int *flags, int *retval, int *preinit_fd)
{
	return 0;
}

int ksu_handle_faccessat(int *dfd, struct filename **filename, int *mode,
			 int *__unused_flags)
{
	return 0;
}

int ksu_handle_stat(int *dfd, struct filename **filename, int *flags)
{
	return 0;
}

void ksu_handle_vfs_fstat(int fd, loff_t *kstat_size_ptr)
{
}

void ksu_handle_sys_read(unsigned int fd)
{
}

int ksu_handle_input_handle_event(unsigned int *type, unsigned int *code,
				  int *value)
{
	return 0;
}

int ksu_handle_setresuid(uid_t ruid, uid_t euid, uid_t suid)
{
	uid_t new_uid = (euid != (uid_t)-1) ? euid : ruid;

	/*
	 * Under APatch, mark standard Android app processes (UID >= 10000)
	 * so SuSFS path/mount/kstat/map hiding applies to them while root
	 * services retain unobstructed visibility.
	 */
	if (new_uid != (uid_t)-1 && (new_uid % 100000) >= 10000) {
		set_thread_flag(TIF_PROC_UMOUNTED);
		set_thread_flag(TIF_PROC_NO_SU);
	} else if (new_uid == 0) {
		clear_thread_flag(TIF_PROC_NO_SU);
	}

	return 0;
}

int ksu_handle_sys_reboot(int magic1, int magic2, unsigned int cmd,
			  void __user **arg)
{
	if (magic1 != KSU_INSTALL_MAGIC1)
		return -EINVAL;

	if (magic2 == SUSFS_MAGIC && current_uid().val == 0) {
		switch (cmd) {
#ifdef CONFIG_KSU_SUSFS_SUS_PATH
		case CMD_SUSFS_ADD_SUS_PATH:
			susfs_add_sus_path(arg);
			return 0;
		case CMD_SUSFS_ADD_SUS_PATH_LOOP:
			susfs_add_sus_path_loop(arg);
			return 0;
		case CMD_SUSFS_SET_SUS_PATH_UID_FILTER:
			susfs_set_sus_path_uid_filter(arg);
			return 0;
#endif
#ifdef CONFIG_KSU_SUSFS_SUS_MOUNT
		case CMD_SUSFS_HIDE_SUS_MNTS_FOR_NON_SU_PROCS:
			susfs_set_hide_sus_mnts_for_non_su_procs(arg);
			return 0;
#endif
#ifdef CONFIG_KSU_SUSFS_SUS_KSTAT
		case CMD_SUSFS_ADD_SUS_KSTAT:
		case CMD_SUSFS_ADD_SUS_KSTAT_STATICALLY:
			susfs_add_sus_kstat(arg);
			return 0;
		case CMD_SUSFS_UPDATE_SUS_KSTAT:
			susfs_update_sus_kstat(arg);
			return 0;
#endif
#ifdef CONFIG_KSU_SUSFS_SPOOF_UNAME
		case CMD_SUSFS_SET_UNAME:
			susfs_set_uname(arg);
			return 0;
#endif
#ifdef CONFIG_KSU_SUSFS_ENABLE_LOG
		case CMD_SUSFS_ENABLE_LOG:
			susfs_enable_log(arg);
			return 0;
#endif
#ifdef CONFIG_KSU_SUSFS_SPOOF_CMDLINE_OR_BOOTCONFIG
		case CMD_SUSFS_SET_CMDLINE_OR_BOOTCONFIG:
			susfs_set_cmdline_or_bootconfig(arg);
			return 0;
#endif
#ifdef CONFIG_KSU_SUSFS_OPEN_REDIRECT
		case CMD_SUSFS_ADD_OPEN_REDIRECT:
			susfs_add_open_redirect(arg);
			return 0;
#endif
#ifdef CONFIG_KSU_SUSFS_SUS_MAP
		case CMD_SUSFS_ADD_SUS_MAP:
			susfs_add_sus_map(arg);
			return 0;
#endif
#ifdef CONFIG_KSU_SUSFS_PRIORITY_UID_FILTER
		case CMD_SUSFS_SET_PRIORITY_UID_FILTER:
			susfs_set_priority_uid_filter(arg);
			return 0;
#endif
		case CMD_SUSFS_ENABLE_AVC_LOG_SPOOFING:
			susfs_set_avc_log_spoofing(arg);
			return 0;
		case CMD_SUSFS_SHOW_ENABLED_FEATURES:
			susfs_get_enabled_features(arg);
			return 0;
		case CMD_SUSFS_SHOW_VARIANT:
			susfs_show_variant(arg);
			return 0;
		case CMD_SUSFS_SHOW_VERSION:
			susfs_show_version(arg);
			return 0;
		default:
			return -EINVAL;
		}
	}

	return -EINVAL;
}

static int __init susfs_apatch_compat_init(void)
{
	static_branch_disable(&ksu_su_compat_enabled);
	static_branch_disable(&ksu_is_init_rc_hook_enabled);
	static_branch_disable(&ksu_is_input_hook_enabled);

	ksu_cred = prepare_kernel_cred(NULL);
	if (!ksu_cred)
		pr_err("susfs_apatch: failed to allocate kernel cred\n");

	susfs_init();
	pr_info("susfs_apatch: standalone SuSFS %s initialized for APatch\n",
		SUSFS_VERSION);
	return 0;
}
late_initcall(susfs_apatch_compat_init);
