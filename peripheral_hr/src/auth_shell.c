/*
 * "auth" shell commands (debug build with overlay-secure-pairing.conf):
 *
 *   auth status                    serial, credentials, handshake state
 *   auth cred begin <gca|cert|key>
 *   auth cred line <PEM line>      one line at a time (spaces allowed)
 *   auth cred end                  store it in trusted storage
 *   auth cred delete               remove all three
 *
 * gateway/tools/provision_engine.py --device xiao drives "cred" from the
 * host. There is no command to read a credential back.
 */

#include <zephyr/kernel.h>

#if defined(CONFIG_SHELL) && defined(CONFIG_WEARABLE_SECURE_PAIRING)

#include <string.h>
#include <hw_id.h>
#include <zephyr/shell/shell.h>

#include "secure_pairing.h"
#include "wearable_creds.h"

static char staging[CONFIG_WEARABLE_CRED_MAX + 1];
static size_t staged;
static int staging_for = -1;

static void clear_staging(void)
{
	memset(staging, 0, sizeof(staging));
	staged = 0;
	staging_for = -1;
}

static int cmd_status(const struct shell *sh, size_t argc, char **argv)
{
	char id[HW_ID_LEN] = "";

	(void)hw_id_get(id, sizeof(id));
	shell_print(sh, "Wearable serial (certificate CN): %s", id);
	for (int i = 0; i < WEARABLE_CRED_COUNT; i++) {
		size_t n;

		shell_print(sh, "  %-4s %s", wearable_cred_name(i),
			    wearable_creds_pem(i, &n) ? "stored" : "missing");
	}
	shell_print(sh, "Last gateway %s, handshake %s", secure_pairing_last_gateway(),
		    secure_pairing_state());
	return 0;
}

static int cmd_begin(const struct shell *sh, size_t argc, char **argv)
{
	for (int i = 0; i < WEARABLE_CRED_COUNT; i++) {
		if (strcmp(argv[1], wearable_cred_name(i)) == 0) {
			clear_staging();
			staging_for = i;
			shell_print(sh, "Send %s lines", argv[1]);
			return 0;
		}
	}
	shell_error(sh, "Unknown credential %s (gca, cert, key)", argv[1]);
	return -EINVAL;
}

static int cmd_line(const struct shell *sh, size_t argc, char **argv)
{
	if (staging_for < 0) {
		shell_error(sh, "No \"auth cred begin\"");
		return -EINVAL;
	}
	/* The shell split the line on spaces: rejoin */
	for (size_t i = 1; i < argc; i++) {
		size_t n = strlen(argv[i]);

		if (staged + n + 2 > sizeof(staging)) {
			shell_error(sh, "Too long (max %d bytes)", CONFIG_WEARABLE_CRED_MAX);
			clear_staging();
			return -ENOMEM;
		}
		memcpy(staging + staged, argv[i], n);
		staged += n;
		staging[staged++] = i + 1 < argc ? ' ' : '\n';
	}
	staging[staged] = '\0';
	shell_print(sh, "ok %u", (unsigned)staged);
	return 0;
}

static int cmd_end(const struct shell *sh, size_t argc, char **argv)
{
	int which = staging_for;
	int err;

	if (which < 0 || staged == 0) {
		shell_error(sh, "Nothing staged");
		return -EINVAL;
	}
	err = wearable_creds_store(which, staging, staged);
	clear_staging();
	if (err) {
		shell_error(sh, "Storing %s failed (%d)", wearable_cred_name(which), err);
		return err;
	}
	shell_print(sh, "stored %s", wearable_cred_name(which));
	return 0;
}

static int cmd_delete(const struct shell *sh, size_t argc, char **argv)
{
	int err = wearable_creds_delete();

	if (err) {
		shell_error(sh, "Delete failed (%d)", err);
		return err;
	}
	shell_print(sh, "Secure pairing credentials deleted");
	return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(auth_cred_cmds,
	SHELL_CMD_ARG(begin, NULL, "Start a credential: gca, cert or key", cmd_begin, 2, 0),
	SHELL_CMD_ARG(line, NULL, "Add one PEM line", cmd_line, 2, 8),
	SHELL_CMD(end, NULL, "Store the credential", cmd_end),
	SHELL_CMD(delete, NULL, "Delete all three", cmd_delete),
	SHELL_SUBCMD_SET_END);

SHELL_STATIC_SUBCMD_SET_CREATE(auth_cmds,
	SHELL_CMD(status, NULL, "Serial, credentials, handshake", cmd_status),
	SHELL_CMD(cred, &auth_cred_cmds, "Provision credentials", NULL),
	SHELL_SUBCMD_SET_END);

SHELL_CMD_REGISTER(auth, &auth_cmds, "Secure pairing with gateways", NULL);

#endif
