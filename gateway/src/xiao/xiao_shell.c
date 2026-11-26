/*
 * "xiao" shell commands (debug build: overlay-debug.conf enables the shell).
 *
 *   xiao list                  XIAOs this gateway knows, versions, update state
 *   xiao ota auto [on|off]     show or set automatic updates
 *   xiao ota check [serial]    check nRF Cloud for a release now (all if no serial)
 *   xiao ota start <serial>    approve that XIAO's update (checks first if needed)
 *
 * The commands only set flags; the work runs on the uplink thread, and its
 * log messages show the result.
 */

#include <zephyr/kernel.h>

#if defined(CONFIG_SHELL)

#include <string.h>
#include <zephyr/shell/shell.h>

#include "xiao.h"
#include "xiao_ota.h"

/* Pinned record with this serial, or NULL. Unpin it when done. */
static struct xiao *pin_by_serial(const char *serial)
{
	struct xiao *dev;
	int pos = -1;

	while ((dev = xiao_pin_next(&pos)) != NULL) {
		if (strcmp(dev->id.serial, serial) == 0) {
			return dev;
		}
		xiao_unpin(dev);
	}
	return NULL;
}

static int cmd_list(const struct shell *sh, size_t argc, char **argv)
{
	struct xiao *dev;
	int pos = -1;
	int count = 0;

	/* Fields owned by other threads are read without locking: display only */
	while ((dev = xiao_pin_next(&pos)) != NULL) {
		shell_print(sh, "%s  %-12s  %s  %s", dev->id.serial,
			    dev->link ? "connected" : "disconnected",
			    dev->id.ota_info_valid ? dev->id.sw_version : "(version unknown)",
			    xiao_ota_state_str(dev->ota.state));
		xiao_unpin(dev);
		count++;
	}
	if (count == 0) {
		shell_print(sh, "No XIAOs");
	}
	shell_print(sh, "Automatic updates: %s", xiao_ota_get_auto() ? "on" : "off");
	return 0;
}

static int cmd_auto(const struct shell *sh, size_t argc, char **argv)
{
	if (argc == 2) {
		if (strcmp(argv[1], "on") == 0) {
			xiao_ota_set_auto(true);
		} else if (strcmp(argv[1], "off") == 0) {
			xiao_ota_set_auto(false);
		} else {
			shell_error(sh, "Use: xiao ota auto [on|off]");
			return -EINVAL;
		}
	}
	shell_print(sh, "Automatic updates: %s", xiao_ota_get_auto() ? "on" : "off");
	return 0;
}

static int cmd_check(const struct shell *sh, size_t argc, char **argv)
{
	struct xiao *dev;

	if (argc == 2) {
		dev = pin_by_serial(argv[1]);
		if (dev == NULL) {
			shell_error(sh, "No XIAO %s (see \"xiao list\")", argv[1]);
			return -ENOENT;
		}
		xiao_ota_request_check(dev);
		xiao_unpin(dev);
	} else {
		int pos = -1;

		while ((dev = xiao_pin_next(&pos)) != NULL) {
			xiao_ota_request_check(dev);
			xiao_unpin(dev);
		}
	}
	shell_print(sh, "Checking; results are logged");
	return 0;
}

static int cmd_start(const struct shell *sh, size_t argc, char **argv)
{
	struct xiao *dev = pin_by_serial(argv[1]);

	if (dev == NULL) {
		shell_error(sh, "No XIAO %s (see \"xiao list\")", argv[1]);
		return -ENOENT;
	}
	xiao_ota_request_start(dev);
	xiao_unpin(dev);
	shell_print(sh, "Update approved; it starts when the XIAO is connected and no other "
			"update is running. Progress is logged");
	return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(xiao_ota_cmds,
	SHELL_CMD_ARG(auto, NULL, "Show or set automatic updates: [on|off]", cmd_auto, 1, 1),
	SHELL_CMD_ARG(check, NULL, "Check for a release now: [serial]", cmd_check, 1, 1),
	SHELL_CMD_ARG(start, NULL, "Approve a XIAO's update: <serial>", cmd_start, 2, 0),
	SHELL_SUBCMD_SET_END);

SHELL_STATIC_SUBCMD_SET_CREATE(xiao_cmds,
	SHELL_CMD_ARG(list, NULL, "List XIAOs and their update state", cmd_list, 1, 0),
	SHELL_CMD(ota, &xiao_ota_cmds, "XIAO firmware updates", NULL),
	SHELL_SUBCMD_SET_END);

SHELL_CMD_REGISTER(xiao, &xiao_cmds, "XIAO wearables", NULL);

#endif /* CONFIG_SHELL */
