/* 🟢 HOW IT WORKS: starts the Vita's network when the game starts, and looks up internet addresses for the engine.
 * The standard library would start the network by itself, but only with a very small buffer, only once, and without a word when it fails.
 * WonkWorks starts it like this file does, and works on a real Vita.
 * 🔴 DEBUG: every step and every error is in godot_loader.log, in lines that begin with [net]. The game can read the last trouble from the
 * environment variable GODOT_VITA_NET. */
#include <errno.h>
#include <netdb.h>
#include <arpa/inet.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

#include <psp2/kernel/threadmgr.h>
#include <psp2/net/net.h>
#include <psp2/net/netctl.h>
#include <psp2/sysmodule.h>

#include "main.h"

#define POOL_SIZE (1024 * 1024)
#define CONNECTED 3

/* The last step that went wrong, for the game. */
static void tell(const char *step, int code) {
	char text[64];
	snprintf(text, sizeof(text), "%s 0x%08x", step, (unsigned int)code);
	setenv("GODOT_VITA_NET", text, 1);
	debugPrintf("[net] %s\n", text);
}

/* Is the Vita connected to a Wi-Fi? */
static int link_state(void) {
	int state = -1;
	int rc = sceNetCtlInetGetState(&state);
	return rc < 0 ? rc : state;
}

/* Called once, before the engine starts. */
void vita_net_start(void) {
	int rc = sceSysmoduleLoadModule(SCE_SYSMODULE_NET);
	debugPrintf("[net] module 0x%08x\n", (unsigned int)rc);
	void *pool = malloc(POOL_SIZE);
	if (!pool) {
		tell("memory", 0);
		return;
	}
	SceNetInitParam param;
	memset(&param, 0, sizeof(param));
	param.memory = pool;
	param.size = POOL_SIZE;
	rc = sceNetInit(&param);
	debugPrintf("[net] init 0x%08x\n", (unsigned int)rc);
	if (rc < 0) {
		free(pool);
		if (rc != (int)SCE_NET_ERROR_EBUSY) {
			tell("init", rc);
		}
	}
	rc = sceNetCtlInit();
	debugPrintf("[net] control 0x%08x, state %d\n", (unsigned int)rc, link_state());
	if (rc < 0 && rc != (int)0x80412102) { /* That one only means "it runs already". */
		tell("control", rc);
	}
}

/* Finds the address of a name such as archive.org. Three tries, and it waits for the Wi-Fi if that is still waking up. */
int vita_getaddrinfo(const char *node, const char *service, const struct addrinfo *hints, struct addrinfo **res) {
	struct in_addr number;
	if (!node || inet_aton(node, &number)) {
		return getaddrinfo(node, service, hints, res);
	}
	for (int wait = 0; wait < 80 && link_state() != CONNECTED; wait++) {
		sceKernelDelayThread(100 * 1000);
	}
	int state = link_state();
	if (state != CONNECTED) {
		tell("wifi", state);
	}
	int rc = -1;
	for (int tries = 0; tries < 3; tries++) {
		SceNetInAddr found;
		memset(&found, 0, sizeof(found));
		int rid = sceNetResolverCreate("godot", NULL, 0);
		if (rid < 0) {
			rc = rid;
			tell("resolver", rc);
		} else {
			rc = sceNetResolverStartNtoa(rid, node, &found, 5 * 1000 * 1000, 2, 0);
			if (rc < 0) {
				int why = 0;
				sceNetResolverGetError(rid, &why);
				debugPrintf("[net] name %s: 0x%08x, inner 0x%08x\n", node, (unsigned int)rc, (unsigned int)why);
			}
			sceNetResolverDestroy(rid);
			if (rc >= 0) {
				const unsigned char *b = (const unsigned char *)&found;
				char text[20];
				snprintf(text, sizeof(text), "%d.%d.%d.%d", b[0], b[1], b[2], b[3]);
				debugPrintf("[net] name %s is %s\n", node, text);
				setenv("GODOT_VITA_NET", "ok", 1);
				struct addrinfo plain;
				memset(&plain, 0, sizeof(plain));
				if (hints) {
					plain.ai_socktype = hints->ai_socktype;
					plain.ai_protocol = hints->ai_protocol;
				}
				plain.ai_family = AF_INET;
				return getaddrinfo(text, service, &plain, res);
			}
		}
		sceKernelDelayThread(500 * 1000);
	}
	tell("name", rc);
	return EAI_NODATA;
}

/* The Vita counts in millionths of a second, and doesn't know that -1000 also means "for ever". So we wait in small steps. */
int vita_poll(struct pollfd fds[], nfds_t many, int timeout) {
	if (timeout >= 0) {
		return poll(fds, many, timeout);
	}
	for (;;) {
		int rc = poll(fds, many, 1000);
		if (rc != 0) {
			return rc;
		}
	}
}

/* The same as connect(), but real problems are written down. "Still busy" and "done already" are no problems. */
int vita_connect(int s, const struct sockaddr *addr, socklen_t len) {
	int rc = connect(s, addr, len);
	if (rc != 0 && errno != EINPROGRESS && errno != EALREADY && errno != EISCONN && errno != EWOULDBLOCK && errno != EAGAIN) {
		int keep = errno;
		tell("connect", keep);
		errno = keep;
	}
	return rc;
}
