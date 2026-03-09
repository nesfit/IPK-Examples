/*
 * IPK
 *
 * Demonstration of non-blocking TCP server socket.
 *
 */

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netinet/in.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#define WELCOME_MSG "Hi, type anything. Connection closes when message starts with 'bye.'.\n"
#define BUFSIZE 1024
#define LISTEN_BACKLOG 1
#define CLOSE_TOKEN "bye."
#define CLOSE_TOKEN_LEN (sizeof(CLOSE_TOKEN) - 1U)
#define RECV_POLL_SLEEP_USEC 100000

typedef enum
{
    STATUS_OK,
    STATUS_ERROR,
} Status;

static Status ParsePort(const char *raw_port, int *port_number)
{
    char *end_ptr = NULL;
    errno = 0;
    long parsed_port = strtol(raw_port, &end_ptr, 10);

    if (errno != 0 || end_ptr == raw_port || *end_ptr != '\0' || parsed_port < 0 || parsed_port > USHRT_MAX)
    {
        fprintf(stderr, "Port number out of range\n");
        return STATUS_ERROR;
    }

    *port_number = (int)parsed_port;
    return STATUS_OK;
}

static Status GetConfigFromArguments(int argc, const char *argv[], int *port_number)
{
    if (argc != 2)
    {
        fprintf(stderr, "usage: %s <port>\n", argv[0]);
        return STATUS_ERROR;
    }

    return ParsePort(argv[1], port_number);
}

static int CreateWelcomeSocket(int port_number)
{
    int welcome_socket = socket(PF_INET6, SOCK_STREAM, 0);
    if (welcome_socket < 0)
    {
        perror("ERROR: socket");
        return -1;
    }

    int on = 1;
    if (setsockopt(welcome_socket, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) < 0)
    {
        perror("ERROR: setsockopt");
        close(welcome_socket);
        return -1;
    }

    struct sockaddr_in6 server_address;
    memset(&server_address, 0, sizeof(server_address));
    server_address.sin6_family = AF_INET6;
    server_address.sin6_addr = in6addr_any;
    server_address.sin6_port = htons((uint16_t)port_number);

    if (bind(welcome_socket, (struct sockaddr *)&server_address, sizeof(server_address)) < 0)
    {
        perror("ERROR: bind");
        close(welcome_socket);
        return -1;
    }

    if (listen(welcome_socket, LISTEN_BACKLOG) < 0)
    {
        perror("ERROR: listen");
        close(welcome_socket);
        return -1;
    }

    return welcome_socket;
}

static Status MakeSocketNonBlocking(int socket_fd)
{
    // Non-blocking mode is the point of this demo: recv returns immediately.
    int flags = fcntl(socket_fd, F_GETFL, 0);
    if (flags < 0)
    {
        perror("ERROR: fcntl(F_GETFL)");
        return STATUS_ERROR;
    }

    if (fcntl(socket_fd, F_SETFL, flags | O_NONBLOCK) < 0)
    {
        perror("ERROR: fcntl(F_SETFL)");
        return STATUS_ERROR;
    }

    return STATUS_OK;
}

static void LogClientInfo(const struct sockaddr_in6 *client_address, const char *client_ip)
{
    printf("INFO: New connection:\n");
    printf("INFO: Client address is %s\n", client_ip);
    printf("INFO: Client port is %d\n", ntohs(client_address->sin6_port));
}

static bool ShouldCloseConnection(const char *buffer, int received_bytes)
{
    // Keep original semantics: close when message starts with "bye.".
    if ((size_t)received_bytes < CLOSE_TOKEN_LEN)
    {
        return false;
    }

    return strncmp(buffer, CLOSE_TOKEN, CLOSE_TOKEN_LEN) == 0;
}

static void HandleClientSession(int comm_socket, const struct sockaddr_in6 *client_address)
{
    char client_ip[INET6_ADDRSTRLEN] = {0};
    char buffer[BUFSIZE + 1] = {0};

    if (inet_ntop(AF_INET6, &client_address->sin6_addr, client_ip, sizeof(client_ip)) != NULL)
    {
        LogClientInfo(client_address, client_ip);
    }

    (void)send(comm_socket, WELCOME_MSG, strlen(WELCOME_MSG), 0);

    for (;;)
    {
        // recv returns immediately because the socket is non-blocking.
        int received_bytes = recv(comm_socket, buffer, BUFSIZE, 0);
        if (received_bytes > 0)
        {
            buffer[received_bytes] = '\0';
            printf("%s", buffer);

            if (ShouldCloseConnection(buffer, received_bytes))
            {
                printf("INFO: Closing connection to %s.\n", client_ip[0] != '\0' ? client_ip : "<unknown>");
                close(comm_socket);
                break;
            }
        }
        else if (received_bytes == 0)
        {
            printf("INFO: %s closed connection.\n", client_ip[0] != '\0' ? client_ip : "<unknown>");
            close(comm_socket);
            break;
        }
        else if (errno == EAGAIN || errno == EWOULDBLOCK)
        {
            // No data available right now; keep polling in this simple demo.
            printf(".");
            fflush(stdout);
            usleep(RECV_POLL_SLEEP_USEC);
        }
        else
        {
            perror("ERROR: recv");
            close(comm_socket);
            break;
        }
    }
}

int main(int argc, const char *argv[])
{
    int port_number = 0;
    if (GetConfigFromArguments(argc, argv, &port_number) != STATUS_OK)
    {
        return EXIT_FAILURE;
    }

    int welcome_socket = CreateWelcomeSocket(port_number);
    if (welcome_socket < 0)
    {
        return EXIT_FAILURE;
    }

    for (;;)
    {
        struct sockaddr_in6 client_address;
        socklen_t client_length = sizeof(client_address);

        int comm_socket = accept(welcome_socket, (struct sockaddr *)&client_address, &client_length);
        if (comm_socket < 0)
        {
            perror("ERROR: accept");
            continue;
        }

        if (MakeSocketNonBlocking(comm_socket) != STATUS_OK)
        {
            close(comm_socket);
            continue;
        }

        HandleClientSession(comm_socket, &client_address);
    }
}
