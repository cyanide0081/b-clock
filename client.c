#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <arpa/inet.h>
#include <sys/socket.h>

#define BUF_SIZE 1024
#define SERVER_IP "127.0.0.1"
#define SERVER_PORT 8000

typedef int i32;
typedef double f64;

f64 get_time();

int main(void)
{
    char *server_ip = SERVER_IP;
    i32 server_port = SERVER_PORT;
    i32 sfd = socket(AF_INET, SOCK_STREAM, 0);
    if (sfd < 0) { perror("socket"); return 1; }

    struct sockaddr_in srv_addr = {
        .sin_family = AF_INET,
        .sin_port = htons(server_port),
    };
    if (inet_pton(AF_INET, server_ip, &srv_addr.sin_addr) <= 0) {
        perror("inet_pton");
        close(sfd);
        return 1;
    }

    if (connect(sfd, (struct sockaddr*)&srv_addr, sizeof(srv_addr)) < 0) {
        perror("connect");
        close(sfd);
        return 1;
    }

    // NOTE(cya): wait for server REQs, reply and apply ADJ
    char buf[BUF_SIZE];
    for (;;) {
        ssize_t bytes = recv(sfd, buf, sizeof(buf) - 1, 0);
        if (bytes <= 0) {
            if (bytes == 0) {
                fprintf(stderr, "Server closed connection\n");
            } else {
                perror("recv");
            }

            break;
        }

        buf[bytes] = '\0';
        if (strncmp(buf, "REQ", 3) == 0) {
            f64 time = get_time();
            i32 len = snprintf(buf, sizeof(buf), "TIME %.9f\n", time);
            if (send(sfd, buf, len, 0) < 0) {
                perror("send TIME");
                break;
            }

            printf("Sent local time: %.6f\n", time);
        } else if (strncmp(buf, "ADJ", 3) == 0) {
            f64 adjustment = 0.0;
            if (sscanf(buf + 3, "%lf", &adjustment) == 1) {
                // NOTE(cya): only printing adjusted time for POC
                f64 time = get_time();
                f64 adjusted = time + adjustment;
                printf("Received adjustment: %+0.9f seconds\n", adjustment);
                printf("Local time before: %.6f, after: %.6f\n", time, adjusted);
            } else {
                fprintf(stderr, "Malformed ADJ: %s\n", buf);
            }
        } else {
            fprintf(stderr, "Unexpected message from server: %s\n", buf);
        }
    }

    close(sfd);
    return 0;
}

f64 get_time()
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}
