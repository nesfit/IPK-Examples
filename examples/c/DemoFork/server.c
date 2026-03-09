/*
 * IPK
 *
 * Demonstration of a basic TCP server with fork.
 *
 */

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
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

static volatile sig_atomic_t keep_running = 1;

static void SigchldHandler(int signal_number)
{
    (void)signal_number;
    while (waitpid(-1, NULL, WNOHANG) > 0)
    {
    }
}

static void SigintHandler(int signal_number)
{
    (void)signal_number;
    keep_running = 0;
}

static Status InstallSignalHandlers(void)
{
    struct sigaction child_action;
    memset(&child_action, 0, sizeof(child_action));
    child_action.sa_handler = SigchldHandler;
    child_action.sa_flags = SA_RESTART;

    if (sigemptyset(&child_action.sa_mask) == -1)
    {
        perror("sigemptyset");
        return STATUS_ERROR;
    }

    if (sigaction(SIGCHLD, &child_action, NULL) == -1)
    {
        perror("sigaction(SIGCHLD)");
        return STATUS_ERROR;
    }

    struct sigaction int_action;
    memset(&int_action, 0, sizeof(int_action));
    int_action.sa_handler = SigintHandler;

    if (sigemptyset(&int_action.sa_mask) == -1)
    {
        perror("sigemptyset");
        return STATUS_ERROR;
    }

    if (sigaction(SIGINT, &int_action, NULL) == -1)
    {
        perror("sigaction(SIGINT)");
        return STATUS_ERROR;
    }

    return STATUS_OK;
}

static Status CreateTcpIpv6Socket(int *socket_fd)
{
    int created_socket = socket(PF_INET6, SOCK_STREAM, 0);
    if (created_socket == -1)
    {
        perror("socket() failed");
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
        perror("setsockopt() failed");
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
        perror("bind() failed");
        return STATUS_ERROR;
    }

    return STATUS_OK;
}

static Status ListenForClients(int socket_fd)
{
    if (listen(socket_fd, LISTEN_BACKLOG) == -1)
    {
        perror("listen() failed");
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
        if (errno == EINTR)
        {
            return STATUS_ERROR;
        }
        perror("accept() failed");
        return STATUS_ERROR;
    }

    *comm_socket = accepted_socket;
    return STATUS_OK;
}

static Status ForkProcess(pid_t *child_pid)
{
    pid_t fork_result = fork();
    if (fork_result == -1)
    {
        perror("fork() failed");
        return STATUS_ERROR;
    }

    *child_pid = fork_result;
    return STATUS_OK;
}

static Status SendWelcomeMessage(int comm_socket)
{
    ssize_t sent_bytes = send(comm_socket, WELCOME_MSG, strlen(WELCOME_MSG), 0);
    if (sent_bytes == -1)
    {
        perror("send");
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

    perror("recv");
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
    pid_t child_pid = getpid();

    if (inet_ntop(AF_INET6, &client_address->sin6_addr, client_ip, sizeof(client_ip)) != NULL)
    {
        printf("New connection (maintained by %d):\n", child_pid);
        printf("%d:Client address is %s\n", child_pid, client_ip);
        printf("%d:Client port is %d\n", child_pid, ntohs(client_address->sin6_port));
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
        printf("%d:%s", child_pid, buffer);

        if (ShouldCloseConnection(buffer, received_bytes))
        {
            break;
        }
    }

    printf("Connection to %s closed\n", client_ip[0] != '\0' ? client_ip : "<unknown>");
    close(comm_socket);
    return STATUS_OK;
}

int main(void)
{
    if (InstallSignalHandlers() != STATUS_OK)
    {
        return EXIT_FAILURE;
    }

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

    while (keep_running)
    {
        struct sockaddr_in6 client_address;
        socklen_t client_length = sizeof(client_address);
        int comm_socket = -1;

        if (AcceptClient(welcome_socket, &comm_socket, &client_address, &client_length) != STATUS_OK)
        {
            continue;
        }

        pid_t child_pid = -1;
        if (ForkProcess(&child_pid) != STATUS_OK)
        {
            close(comm_socket);
            continue;
        }

        if (child_pid == 0)
        {
            close(welcome_socket);
            (void)HandleClientSession(comm_socket, &client_address);
            return EXIT_SUCCESS;
        }

        close(comm_socket);
    }

    close(welcome_socket);
    fprintf(stderr, "\nOk, I'm out.\n");
    return EXIT_SUCCESS;
}
