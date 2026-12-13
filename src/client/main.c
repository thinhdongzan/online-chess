#include "client/cli.h"
#include "common/protocol.h"

#include <arpa/inet.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

static int send_all(int fd, const uint8_t *buf, size_t len)
{
    size_t sent = 0U;
    while (sent < len) {
        ssize_t n = send(fd, buf + sent, len - sent, 0);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (n == 0) {
            return -1;
        }
        sent += (size_t)n;
    }
    return 0;
}

int main(int argc, char *argv[])
{
    const char *server_ip = "127.0.0.1";
    uint16_t port = 8080U;
    const char *log_dir = "logs";

    if (argc >= 2) {
        server_ip = argv[1];
    }
    if (argc >= 3) {
        long parsed = strtol(argv[2], NULL, 10);
        if (parsed <= 0 || parsed > 65535) {
            fprintf(stderr, "Usage: %s [server_ip] [port] [log_dir]\n", argv[0]);
            return 1;
        }
        port = (uint16_t)parsed;
    }
    if (argc >= 4) {
        log_dir = argv[3];
    }

    signal(SIGPIPE, SIG_IGN);

    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0) {
        perror("socket");
        return 1;
    }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (inet_pton(AF_INET, server_ip, &addr.sin_addr) != 1) {
        fprintf(stderr, "Invalid IPv4 address: %s\n", server_ip);
        close(sock);
        return 1;
    }

    if (connect(sock, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("connect");
        close(sock);
        return 1;
    }

    printf("Connected to Online Chess server %s:%u. Type 'help' for commands.\n> ",
           server_ip, (unsigned int)port);
    fflush(stdout);

    CliState cli;
    cli_state_init(&cli, log_dir);

    FrameBuffer recv_buf;
    protocol_buffer_init(&recv_buf);

    uint8_t read_chunk[4096];
    char json_buf[PROTOCOL_MAX_PAYLOAD_SIZE + 1U];
    char display_buf[18432];
    uint8_t out_frame[PROTOCOL_MAX_FRAME_SIZE];
    char line[512];

    while (!cli.quit_requested) {
        fd_set readfds;
        FD_ZERO(&readfds);
        FD_SET(sock, &readfds);
        FD_SET(STDIN_FILENO, &readfds);
        int max_fd = (sock > STDIN_FILENO) ? sock : STDIN_FILENO;

        int ready = select(max_fd + 1, &readfds, NULL, NULL, NULL);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            perror("select");
            break;
        }

        if (FD_ISSET(sock, &readfds)) {
            ssize_t n = recv(sock, read_chunk, sizeof(read_chunk), 0);
            if (n <= 0) {
                printf("\nServer closed the connection.\n");
                break;
            }
            if (protocol_buffer_append(&recv_buf, read_chunk, (size_t)n) != PROTO_OK) {
                fprintf(stderr, "\nProtocol buffer overflow.\n");
                break;
            }

            for (;;) {
                size_t json_len = 0U;
                ProtocolStatus st = protocol_next_frame(&recv_buf, json_buf,
                                                        sizeof(json_buf), &json_len);
                if (st == PROTO_NEED_MORE) {
                    break;
                }
                if (st != PROTO_OK) {
                    fprintf(stderr, "\nInvalid frame received from server.\n");
                    cli.quit_requested = 1;
                    break;
                }
                (void)cli_handle_event(&cli, json_buf, json_len,
                                       display_buf, sizeof(display_buf));
                if (display_buf[0] != '\0') {
                    printf("\n%s\n> ", display_buf);
                    fflush(stdout);
                }
            }
        }

        if (!cli.quit_requested && FD_ISSET(STDIN_FILENO, &readfds)) {
            if (fgets(line, sizeof(line), stdin) == NULL) {
                break;
            }
            size_t frame_len = 0U;
            CliInputStatus ist = cli_handle_input(&cli, line,
                                                  out_frame, sizeof(out_frame), &frame_len,
                                                  display_buf, sizeof(display_buf));
            if (ist == CLI_INPUT_SEND_FRAME) {
                if (send_all(sock, out_frame, frame_len) != 0) {
                    perror("send");
                    break;
                }
            } else if (display_buf[0] != '\0') {
                printf("%s\n", display_buf);
            }
            if (!cli.quit_requested) {
                printf("> ");
                fflush(stdout);
            }
        }
    }

    cli_state_cleanup(&cli);
    close(sock);
    return 0;
}
