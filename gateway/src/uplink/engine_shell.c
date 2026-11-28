/*
 * "engine" shell commands (debug build: overlay-debug.conf enables the shell).
 *
 *   engine status                  serial, credentials, host, last result
 *   engine send                    run a batch round now
 *   engine cred begin <ca|cert|key>
 *   engine cred line <PEM line>    one line at a time (spaces allowed)
 *   engine cred end                store it in TF-M Protected Storage
 *   engine cred delete             remove all three
 *
 * gateway/tools/provision_engine.py drives "cred" from the host. There is no
 * command to read a credential back.
 */

#include <zephyr/kernel.h>

#if defined(CONFIG_SHELL)

#include <stdlib.h>
#include <string.h>
#include <zephyr/shell/shell.h>

#include "engine_creds.h"
#include "vitals.h"

static char staging[CONFIG_GATEWAY_ENGINE_CRED_MAX + 1];
static size_t staged;
static int staging_for = -1;

static int parse_cred(const char *name)
{
	for (int i = 0; i < ENGINE_CRED_COUNT; i++) {
		if (strcmp(name, engine_cred_name(i)) == 0) {
			return i;
		}
	}
	return -1;
}

static void clear_staging(void)
{
	memset(staging, 0, sizeof(staging));
	staged = 0;
	staging_for = -1;
}

static int cmd_status(const struct shell *sh, size_t argc, char **argv)
{
	shell_print(sh, "Gateway serial (certificate CN): %s", vitals_gateway_serial());
	shell_print(sh, "Engine: %s:%d%s", CONFIG_GATEWAY_ENGINE_HOST, CONFIG_GATEWAY_ENGINE_PORT,
		    CONFIG_GATEWAY_ENGINE_PATH);
	for (int i = 0; i < ENGINE_CRED_COUNT; i++) {
		size_t n = engine_creds_size(i);

		shell_print(sh, "  %-4s %s", engine_cred_name(i), n ? "stored" : "missing");
	}
	shell_print(sh, "Boot %u, last result %d", engine_boot_count(), vitals_last_status());
	return 0;
}

static int cmd_send(const struct shell *sh, size_t argc, char **argv)
{
	vitals_send_now();
	shell_print(sh, "Batch round queued (see log)");
	return 0;
}

static int cmd_begin(const struct shell *sh, size_t argc, char **argv)
{
	int which = parse_cred(argv[1]);

	if (which < 0) {
		shell_error(sh, "Unknown credential %s (ca, cert, key, wca)", argv[1]);
		return -EINVAL;
	}
	clear_staging();
	staging_for = which;
	shell_print(sh, "Send %s lines", argv[1]);
	return 0;
}

static int cmd_line(const struct shell *sh, size_t argc, char **argv)
{
	if (staging_for < 0) {
		shell_error(sh, "No \"engine cred begin\"");
		return -EINVAL;
	}
	/* The shell split the line on spaces ("-----BEGIN CERTIFICATE-----"): rejoin */
	for (size_t i = 1; i < argc; i++) {
		size_t n = strlen(argv[i]);

		if (staged + n + 2 > sizeof(staging)) {
			shell_error(sh, "Too long (max %d bytes)", CONFIG_GATEWAY_ENGINE_CRED_MAX);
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
	err = engine_creds_store(which, staging, staged);
	clear_staging();
	if (err) {
		shell_error(sh, "Storing %s failed (%d)", engine_cred_name(which), err);
		return err;
	}
	shell_print(sh, "stored %s", engine_cred_name(which));
	return 0;
}

static int cmd_delete(const struct shell *sh, size_t argc, char **argv)
{
	int err = engine_creds_delete();

	if (err) {
		shell_error(sh, "Delete failed (%d)", err);
		return err;
	}
	shell_print(sh, "Engine credentials deleted");
	return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(engine_cred_cmds,
	SHELL_CMD_ARG(begin, NULL, "Start a credential: ca, cert, key or wca", cmd_begin, 2, 0),
	SHELL_CMD_ARG(line, NULL, "Add one PEM line", cmd_line, 2, 8),
	SHELL_CMD(end, NULL, "Store the credential", cmd_end),
	SHELL_CMD(delete, NULL, "Delete all engine credentials", cmd_delete),
	SHELL_SUBCMD_SET_END);

SHELL_STATIC_SUBCMD_SET_CREATE(engine_cmds,
	SHELL_CMD(status, NULL, "Engine settings and credential state", cmd_status),
	SHELL_CMD(send, NULL, "Send a batch now", cmd_send),
	SHELL_CMD(cred, &engine_cred_cmds, "Provision credentials", NULL),
	SHELL_SUBCMD_SET_END);

SHELL_CMD_REGISTER(engine, &engine_cmds, "Integration engine", NULL);

#endif /* CONFIG_SHELL */
