#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/select.h>

#define ADDRESS "127.0.0.1"
#define PORT 8000

#define MAX_CLIENTS FD_SETSIZE
#define BUF_SIZE 1024
#define POLL_INTERVAL_SECONDS 10
#define DEADLINE_OFFSET_SECONDS 2.0

#define max(a, b) a > b ? a : b

typedef int i32;
typedef double f64;

struct timeval tv_from_f64(f64 value);
f64 get_time();
i32 create_and_bind(const char *address, i32 port);

/* NOTE(cya): message types:
 * "REQ" -> time request from server
 * "TIME <f64>" -> time response from client in unix nanos
 * "ADJ <f64>" -> signed adjustment to be made by client
 */
int main(void)
{
    i32 active_clients = 0;
    i32 listen_fd = create_and_bind(ADDRESS, PORT);
    printf("Server listening on %s:%d\n", ADDRESS, PORT);

    fd_set master_set, read_set;
    i32 maxfd = listen_fd;
    FD_ZERO(&master_set);
    FD_SET(listen_fd, &master_set);

    i32 clients[MAX_CLIENTS];
    for (i32 i = 0; i < MAX_CLIENTS; i++) {
        clients[i] = -1;
    }

    f64 last_poll = get_time();
    char buf[BUF_SIZE];
    for (;;) {
        read_set = master_set;
        f64 now = get_time();
        f64 to_wait = POLL_INTERVAL_SECONDS - (now - last_poll);
        to_wait = max(to_wait, 0.0);

        struct timeval tv_to_wait = tv_from_f64(to_wait);
        i32 ready = select(maxfd + 1, &read_set, NULL, NULL, &tv_to_wait);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }

            perror("select");
            break;
        }

        if (FD_ISSET(listen_fd, &read_set)) {
            struct sockaddr_in cli_addr;
            socklen_t len = sizeof(cli_addr);
            i32 cfd = accept(listen_fd, (struct sockaddr*)&cli_addr, &len);
            if (cfd >= 0) {
                active_clients += 1;

                FD_SET(cfd, &master_set);
                if (cfd > maxfd) {
                    maxfd = cfd;
                }

                bool placed = false;
                for (i32 i = 0; i < MAX_CLIENTS; i++) {
                    if (clients[i] < 0) {
                        clients[i] = cfd;
                        placed = true;
                        break;
                    }
                }

                if (!placed) {
                    fprintf(stderr, "Too many clients\n");
                    close(cfd);
                    FD_CLR(cfd, &master_set);
                } else {
                    char buf[INET_ADDRSTRLEN];
                    size_t size = sizeof(buf);
                    i32 family = cli_addr.sin_family;
                    inet_ntop(family, &cli_addr.sin_addr, buf, size);
                    printf(
                        "Accepted connection from %s:%d (fd=%d)\n",
                        buf,
                        ntohs(cli_addr.sin_port),
                        cfd
                    );
                }
            }
        }

        for (i32 i = 0; i < MAX_CLIENTS; i++) {
            i32 cfd = clients[i];
            if (cfd < 0) {
                continue;
            }

            if (FD_ISSET(cfd, &read_set)) {
                ssize_t bytes = recv(cfd, buf, sizeof(buf)-1, 0);
                if (bytes <= 0) {
                    if (bytes == 0) {
                        printf("Client fd %d disconnected\n", cfd);
                    } else {
                        perror("recv");
                    }

                    close(cfd);
                    FD_CLR(cfd, &master_set);
                    clients[i] = -1;
                    active_clients -= 1;
                } else {
                    buf[bytes] = '\0';
                    printf("Unexpected message from fd %d: %s\n", cfd, buf);
                }
            }
        }

        now = get_time();
        if (now - last_poll >= POLL_INTERVAL_SECONDS) {
            last_poll = now;
            // NOTE(cya): broadcast REQ to clients
            for (i32 i = 0; i < MAX_CLIENTS; i++) {
                i32 cfd = clients[i];
                if (cfd < 0) {
                    continue;
                }

                if (send(cfd, "REQ\n", 4, 0) < 0) {
                    perror("send REQ");
                    close(cfd);
                    FD_CLR(cfd, &master_set);
                    clients[i] = -1;
                }
            }

            f64 server_time = get_time();
            f64 client_times[MAX_CLIENTS] = {0};

            f64 deadline = get_time() + DEADLINE_OFFSET_SECONDS;
            while (get_time() < deadline) {
                fd_set rset;
                FD_ZERO(&rset);
                i32 local_max = 0;
                for (i32 i = 0; i < MAX_CLIENTS; i++) {
                    if (clients[i] >= 0) {
                        FD_SET(clients[i], &rset);
                        if (clients[i] > local_max) {
                            local_max = clients[i];
                        }
                    }
                }

                f64 rem = deadline - get_time();
                if (rem < 0) {
                    break;
                }

                struct timeval tv_deadline = tv_from_f64(rem);
                i32 read = select(
                    local_max + 1,
                    &rset,
                    NULL,
                    NULL,
                    &tv_deadline
                );
                if (read <= 0) {
                    break;
                }

                for (i32 i = 0; i < MAX_CLIENTS; i++) {
                    i32 cfd = clients[i];
                    if (cfd < 0) {
                        continue;
                    }

                    if (FD_ISSET(cfd, &rset)) {
                        ssize_t bytes = recv(cfd, buf, sizeof(buf) - 1, 0);
                        if (bytes <= 0) {
                            if (bytes == 0){
                                printf("Client fd %d disconnected during TIME collection\n", cfd);
                            } else {
                                perror("recv TIME");
                            }

                            close(cfd);
                            FD_CLR(cfd, &master_set);
                            clients[i] = -1;
                        } else {
                            buf[bytes] = '\0';
                            f64 time = 0.0;
                            if (sscanf(buf, "TIME %lf", &time) == 1) {
                                printf("Got TIME from fd %d: %.6f\n", cfd, time);

                                client_times[i] = time;
                            } else {
                                printf("Malformed TIME from fd %d: %s\n", cfd, buf);
                            }
                        }
                    }
                }
            }

            i32 count = 1;
            f64 sum = server_time;
            for (i32 i = 0; i < MAX_CLIENTS; i++) {
                if (clients[i] >= 0 && client_times[i] != 0.0) {
                    sum += client_times[i];
                    count += 1;
                }
            }

            f64 average = sum / (f64)count;
            printf(
                "Server time: %.6f, average: %.6f (active clients: %d)\n",
                server_time,
                average,
                active_clients
            );

            for (i32 i = 0; i < MAX_CLIENTS; i++) {
                i32 cfd = clients[i];
                if (cfd < 0) {
                    continue;
                }

                f64 ctime = client_times[i];
                if (ctime == 0.0) {
                    continue;
                }

                f64 adjustment = average - ctime;
                i32 len = snprintf(buf, sizeof(buf), "ADJ %.9f\n", adjustment);
                if (send(cfd, buf, len, 0) < 0) {
                    perror("send ADJ");
                    close(cfd);
                    FD_CLR(cfd, &master_set);
                    clients[i] = -1;
                } else {
                    printf("Sent ADJ to fd %d: %.9f\n", cfd, adjustment);
                }
            }
        }
    }

    close(listen_fd);
    return 0;
}

struct timeval tv_from_f64(f64 value)
{
    i32 truncated = (i32)value;
    return (struct timeval){
        .tv_sec = truncated,
        .tv_usec = (i32)((value - (f64)truncated) * 1e6),
    };
}

f64 get_time()
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

i32 create_and_bind(const char *address, i32 port)
{
    i32 opt = 1;
    i32 sfd = socket(AF_INET, SOCK_STREAM, 0);
    if (sfd < 0) {
        perror("socket");
        exit(1);
    }

    setsockopt(sfd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    struct sockaddr_in addr = {
        .sin_family = AF_INET,
        .sin_port = htons(port),
    };

    inet_pton(addr.sin_family, address, &(addr.sin_addr));

    if (bind(sfd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        perror("bind");
        close(sfd);
        exit(1);
    }
    if (listen(sfd, 10) < 0) {
        perror("listen");
        close(sfd);
        exit(1);
    }

    return sfd;
}
