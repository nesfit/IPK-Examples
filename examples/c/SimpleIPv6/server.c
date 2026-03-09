/*
 * IPK
 *
 * Demo TCP server accepting IPv6 communication.
 *
 */

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#define WELCOME_MSG "Hi, type anything. Connection closes when message starts with 'bye.'.\n"
#define SERVER_PORT 11111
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
    RECV_ERROR,
} RecvStatus;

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
    int optval = 1;
    if (setsockopt(socket_fd, SOL_SOCKET, SO_REUSEADDR, &optval, sizeof(optval)) == -1)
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

static Status HandleClientSession(int comm_socket, const struct sockaddr_in6 *client_address)
{
    char client_ip[INET6_ADDRSTRLEN] = {0};
    char buffer[BUFSIZE + 1] = {0};

    if (inet_ntop(AF_INET6, &client_address->sin6_addr, client_ip, sizeof(client_ip)) != NULL)
    {
        printf("INFO: New connection:\n");
        printf("INFO: Client address is %s\n", client_ip);
        printf("INFO: Client port is %d\n", ntohs(client_address->sin6_port));
    }
    else
    {
        strcpy(client_ip, "<unknown>");
    }

    if (SendWelcomeMessage(comm_socket) != STATUS_OK)
    {
        close(comm_socket);
        return STATUS_ERROR;
    }

    for (;;)
    {
        int received_bytes = 0;
        RecvStatus recv_status = ReceiveChunk(comm_socket, buffer, BUFSIZE, &received_bytes);

        if (recv_status == RECV_ERROR)
        {
            close(comm_socket);
            return STATUS_ERROR;
        }

        if (recv_status == RECV_PEER_CLOSED)
        {
            break;
        }

        buffer[received_bytes] = '\0';
        printf("%s", buffer);

        if (ShouldCloseConnection(buffer, received_bytes))
        {
            break;
        }
    }

    printf("INFO: Connection to %s closed.\n", client_ip);
    close(comm_socket);
    return STATUS_OK;
}

int main(void)
{
    int welcome_socket = -1;
    if (CreateTcpIpv6Socket(&welcome_socket) != STATUS_OK)
    {
        return EXIT_FAILURE;
    }

    if (EnableReuseAddr(welcome_socket) != STATUS_OK ||
        BindIpv6Any(welcome_socket, SERVER_PORT) != STATUS_OK ||
        ListenForClients(welcome_socket) != STATUS_OK)
    {
        close(welcome_socket);
        return EXIT_FAILURE;
    }

    printf("INFO: Server listening on port %d\n", SERVER_PORT);

    for (;;)
    {
        struct sockaddr_in6 client_address;
        socklen_t client_length = sizeof(client_address);
        int comm_socket = -1;

        if (AcceptClient(welcome_socket, &comm_socket, &client_address, &client_length) != STATUS_OK)
        {
            continue;
        }

        (void)HandleClientSession(comm_socket, &client_address);
    }
}
