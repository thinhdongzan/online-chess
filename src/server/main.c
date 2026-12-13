#include "server/network.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static volatile sig_atomic_t g_running = 1;

static void handle_signal(int sig)
{
    (void)sig;
    g_running = 0;
}

static uint64_t monotonic_now_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
        return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
    }
    return (uint64_t)time(NULL) * 1000ULL;
}

int main(int argc, char *argv[])
{
    uint16_t port = 8080U;
    const char *db_path = "chess.db";

    if (argc >= 2) {
        long parsed = strtol(argv[1], NULL, 10);
        if (parsed <= 0 || parsed > 65535) {
            fprintf(stderr, "Usage: %s [port] [db_path]\n", argv[0]);
            return 1;
        }
        port = (uint16_t)parsed;
    }
    if (argc >= 3) {
        db_path = argv[2];
    }

    signal(SIGPIPE, SIG_IGN);
    signal(SIGINT, handle_signal);
    signal(SIGTERM, handle_signal);

    ServerApp *app = (ServerApp *)calloc(1U, sizeof(ServerApp));
    if (app == NULL) {
        fprintf(stderr, "Failed to allocate server state\n");
        return 1;
    }

    if (server_app_init(app, db_path) != NET_OK) {
        fprintf(stderr, "Failed to initialize server storage (%s)\n", db_path);
        free(app);
        return 1;
    }

    if (server_app_listen(app, "0.0.0.0", port, NETWORK_DEFAULT_BACKLOG) != NET_OK) {
        fprintf(stderr, "Failed to bind/listen on port %u\n", (unsigned int)port);
        server_app_shutdown(app);
        free(app);
        return 1;
    }

    printf("Online Chess server listening on 0.0.0.0:%u (db=%s)\n",
           (unsigned int)network_server_get_port(&app->net), db_path);
    fflush(stdout);

    while (g_running) {
        if (server_app_step(app, 100, monotonic_now_ms()) < 0) {
            break;
        }
    }

    printf("Shutting down Online Chess server...\n");
    server_app_shutdown(app);
    free(app);
    return 0;
}
