/*
 * IPK
 *
 * Demonstration of TCP server implementation using select.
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
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#define WELCOME_MSG "Hi, type anything. Connection closes when message starts with 'bye.'.\n"
#define BUFSIZE 1024
#define LISTEN_BACKLOG 1
#define CLOSE_TOKEN "bye."
#define CLOSE_TOKEN_LEN (sizeof(CLOSE_TOKEN) - 1U)

typedef enum
{
    STATUS_OK,
    STATUS_ERROR,
} Status;

typedef enum
{
    RECV_DATA,
    RECV_PEER_CLOSED,
    RECV_WOULD_BLOCK,
    RECV_ERROR,
} RecvStatus;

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

static Status CreateTcpIpv6Socket(int *socket_fd)
{
    int created_socket = socket(PF_INET6, SOCK_STREAM, 0);
    if (created_socket == -1)
    {
        perror("ERROR: socket");
        return STATUS_ERROR;
    }

    *socket_fd = created_socket;
    return STATUS_OK;
}

static Status EnableReuseAddr(int socket_fd)
{
    int on = 1;
    if (setsockopt(socket_fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) == -1)
    {
        perror("ERROR: setsockopt");
        return STATUS_ERROR;
    }

    return STATUS_OK;
}

static Status BindIpv6Any(int socket_fd, int port)
{
    struct sockaddr_in6 server_address;
    memset(&server_address, 0, sizeof(server_address));
    server_address.sin6_family = AF_INET6;
    server_address.sin6_addr = in6addr_any;
    server_address.sin6_port = htons((uint16_t)port);

    if (bind(socket_fd, (struct sockaddr *)&server_address, sizeof(server_address)) == -1)
    {
        perror("ERROR: bind");
        return STATUS_ERROR;
    }

    return STATUS_OK;
}

static Status ListenForClients(int socket_fd)
{
    if (listen(socket_fd, LISTEN_BACKLOG) == -1)
    {
        perror("ERROR: listen");
        return STATUS_ERROR;
    }

    return STATUS_OK;
}

static Status AcceptClient(int welcome_socket,
                           int *comm_socket,
                           struct sockaddr_in6 *client_address,
                           socklen_t *client_length)
{
    int accepted_socket = accept(welcome_socket, (struct sockaddr *)client_address, client_length);
    if (accepted_socket == -1)
    {
        perror("ERROR: accept");
        return STATUS_ERROR;
    }

    *comm_socket = accepted_socket;
    return STATUS_OK;
}

static Status MakeSocketNonBlocking(int socket_fd)
{
    int flags = fcntl(socket_fd, F_GETFL, 0);
    if (flags == -1)
    {
        perror("ERROR: fcntl(F_GETFL)");
        return STATUS_ERROR;
    }

    if (fcntl(socket_fd, F_SETFL, flags | O_NONBLOCK) == -1)
    {
        perror("ERROR: fcntl(F_SETFL)");
        return STATUS_ERROR;
    }

    return STATUS_OK;
}

static Status SendWelcomeMessage(int comm_socket)
{
    ssize_t sent_bytes = send(comm_socket, WELCOME_MSG, strlen(WELCOME_MSG), 0);
    if (sent_bytes == -1)
    {
        perror("ERROR: send");
        return STATUS_ERROR;
    }

    return STATUS_OK;
}

static RecvStatus ReceiveChunk(int comm_socket, char *buffer, size_t buffer_size, int *received_bytes)
{
    int recv_result = recv(comm_socket, buffer, buffer_size, 0);
    if (recv_result > 0)
    {
        *received_bytes = recv_result;
        return RECV_DATA;
    }

    if (recv_result == 0)
    {
        return RECV_PEER_CLOSED;
    }

    if (errno == EAGAIN || errno == EWOULDBLOCK)
    {
        return RECV_WOULD_BLOCK;
    }

    perror("ERROR: recv");
    return RECV_ERROR;
}

static bool ShouldCloseConnection(const char *buffer, int received_bytes)
{
    if ((size_t)received_bytes < CLOSE_TOKEN_LEN)
    {
        return false;
    }

    return strncmp(buffer, CLOSE_TOKEN, CLOSE_TOKEN_LEN) == 0;
}

static void LogClientInfo(const struct sockaddr_in6 *client_address, const char *client_ip)
{
    printf("INFO: New connection:\n");
    printf("INFO: Client address is %s\n", client_ip);
    printf("INFO: Client port is %d\n", ntohs(client_address->sin6_port));
}

static Status HandleSocketRead(int comm_socket, const char *client_ip)
{
    char buffer[BUFSIZE + 1] = {0};
    int received_bytes = 0;
    RecvStatus recv_status = ReceiveChunk(comm_socket, buffer, BUFSIZE, &received_bytes);

    if (recv_status == RECV_WOULD_BLOCK)
    {
        return STATUS_OK;
    }

    if (recv_status == RECV_ERROR)
    {
        return STATUS_ERROR;
    }

    if (recv_status == RECV_PEER_CLOSED)
    {
        printf("INFO: %s closed connection.\n", client_ip);
        return STATUS_ERROR;
    }

    buffer[received_bytes] = '\0';
    printf("%s", buffer);

    if (ShouldCloseConnection(buffer, received_bytes))
    {
        printf("INFO: Closing conection to %s.\n", client_ip);
        return STATUS_ERROR;
    }

    return STATUS_OK;
}

static Status HandleStdinRead(int comm_socket)
{
    char input[BUFSIZE] = {0};
    if (fgets(input, BUFSIZE, stdin) == NULL)
    {
        return STATUS_OK;
    }

    size_t length = strlen(input);
    if (length == 0)
    {
        return STATUS_OK;
    }

    ssize_t sent = send(comm_socket, input, length, 0);
    if (sent == -1)
    {
        perror("ERROR: send");
        return STATUS_ERROR;
    }

    return STATUS_OK;
}

static void HandleClientSession(int comm_socket, const struct sockaddr_in6 *client_address)
{
    char client_ip[INET6_ADDRSTRLEN] = {0};
    if (inet_ntop(AF_INET6, &client_address->sin6_addr, client_ip, sizeof(client_ip)) != NULL)
    {
        LogClientInfo(client_address, client_ip);
    }
    else
    {
        strcpy(client_ip, "<unknown>");
    }

    if (SendWelcomeMessage(comm_socket) != STATUS_OK)
    {
        close(comm_socket);
        return;
    }

    for (;;)
    {
        fd_set read_fds;
        FD_ZERO(&read_fds);
        FD_SET(comm_socket, &read_fds);
        FD_SET(STDIN_FILENO, &read_fds);

        int max_fd = comm_socket > STDIN_FILENO ? comm_socket : STDIN_FILENO;
        int select_result = select(max_fd + 1, &read_fds, NULL, NULL, NULL);
        if (select_result == -1)
        {
            if (errno == EINTR)
            {
                continue;
            }

            perror("ERROR: select");
            break;
        }

        printf("*");
        fflush(stdout);

        if (FD_ISSET(comm_socket, &read_fds) && HandleSocketRead(comm_socket, client_ip) != STATUS_OK)
        {
            break;
        }

        if (FD_ISSET(STDIN_FILENO, &read_fds) && HandleStdinRead(comm_socket) != STATUS_OK)
        {
            break;
        }
    }

    close(comm_socket);
}

int main(int argc, const char *argv[])
{
    int port_number = 0;
    if (GetConfigFromArguments(argc, argv, &port_number) != STATUS_OK)
    {
        return EXIT_FAILURE;
    }

    int welcome_socket = -1;
    if (CreateTcpIpv6Socket(&welcome_socket) != STATUS_OK)
    {
        return EXIT_FAILURE;
    }

    if (EnableReuseAddr(welcome_socket) != STATUS_OK ||
        BindIpv6Any(welcome_socket, port_number) != STATUS_OK ||
        ListenForClients(welcome_socket) != STATUS_OK)
    {
        close(welcome_socket);
        return EXIT_FAILURE;
    }

    for (;;)
    {
        struct sockaddr_in6 client_address;
        socklen_t client_length = sizeof(client_address);
        int comm_socket = -1;

        if (AcceptClient(welcome_socket, &comm_socket, &client_address, &client_length) != STATUS_OK)
        {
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
