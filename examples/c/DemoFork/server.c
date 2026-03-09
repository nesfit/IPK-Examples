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

static volatile sig_atomic_t keep_running = 1;

// Reap terminated child processes to avoid zombies.
static void SigchldHandler(int signal_number)
{
    (void)signal_number;

    while (waitpid(-1, NULL, WNOHANG) > 0)
    {
        // Intentionally empty: loop reaps all finished children.
    }
}

static void SigintHandler(int signal_number)
{
    (void)signal_number;
    keep_running = 0;
}

static int InstallSignalHandlers(void)
{
    struct sigaction child_action;
    memset(&child_action, 0, sizeof(child_action));
    child_action.sa_handler = SigchldHandler;
    child_action.sa_flags = SA_RESTART;

    if (sigemptyset(&child_action.sa_mask) == -1)
    {
        perror("sigemptyset");
        return -1;
    }

    if (sigaction(SIGCHLD, &child_action, NULL) == -1)
    {
        perror("sigaction(SIGCHLD)");
        return -1;
    }

    struct sigaction int_action;
    memset(&int_action, 0, sizeof(int_action));
    int_action.sa_handler = SigintHandler;

    if (sigemptyset(&int_action.sa_mask) == -1)
    {
        perror("sigemptyset");
        return -1;
    }

    if (sigaction(SIGINT, &int_action, NULL) == -1)
    {
        perror("sigaction(SIGINT)");
        return -1;
    }

    return 0;
}

static int CreateWelcomeSocket(void)
{
    // IPv6 TCP welcome socket.
    int welcome_socket = socket(PF_INET6, SOCK_STREAM, 0);
    if (welcome_socket < 0)
    {
        perror("socket() failed");
        return -1;
    }

    int optval = 1;
    if (setsockopt(welcome_socket, SOL_SOCKET, SO_REUSEADDR, &optval, sizeof(optval)) < 0)
    {
        perror("setsockopt() failed");
    }

    struct sockaddr_in6 server_address;
    memset(&server_address, 0, sizeof(server_address));
    server_address.sin6_family = AF_INET6;
    server_address.sin6_addr = in6addr_any;
    server_address.sin6_port = htons(SERVER_PORT);

    if (bind(welcome_socket, (struct sockaddr *)&server_address, sizeof(server_address)) < 0)
    {
        perror("bind() failed");
        close(welcome_socket);
        return -1;
    }

    if (listen(welcome_socket, LISTEN_BACKLOG) < 0)
    {
        perror("listen() failed");
        close(welcome_socket);
        return -1;
    }

    return welcome_socket;
}

static bool ShouldCloseConnection(const char *buffer, int received_bytes)
{
    // Keep original demo semantics: close when first four chars are "bye.".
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
    pid_t child_pid = getpid();

    if (inet_ntop(AF_INET6, &client_address->sin6_addr, client_ip, sizeof(client_ip)) != NULL)
    {
        printf("New connection (maintained by %d):\n", child_pid);
        printf("%d:Client address is %s\n", child_pid, client_ip);
        printf("%d:Client port is %d\n", child_pid, ntohs(client_address->sin6_port));
    }

    (void)send(comm_socket, WELCOME_MSG, strlen(WELCOME_MSG), 0);

    for (;;)
    {
        // TCP is stream-oriented; each recv may return only part of a logical message.
        int received_bytes = recv(comm_socket, buffer, BUFSIZE, 0);
        if (received_bytes <= 0)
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
}

int main(void)
{
    if (InstallSignalHandlers() < 0)
    {
        return EXIT_FAILURE;
    }

    int welcome_socket = CreateWelcomeSocket();
    if (welcome_socket < 0)
    {
        return EXIT_FAILURE;
    }

    printf("INFO: Server listening on port %d\n", SERVER_PORT);

    while (keep_running)
    {
        struct sockaddr_in6 client_address;
        socklen_t client_length = sizeof(client_address);

        // Parent accepts clients and forks dedicated child handlers.
        int comm_socket = accept(welcome_socket, (struct sockaddr *)&client_address, &client_length);
        if (comm_socket < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }

            perror("accept() failed");
            continue;
        }

        pid_t child_pid = fork();
        if (child_pid < 0)
        {
            perror("fork() failed");
            close(comm_socket);
            continue;
        }

        if (child_pid == 0)
        {
            // Child does not accept new clients.
            close(welcome_socket);
            HandleClientSession(comm_socket, &client_address);
            return EXIT_SUCCESS;
        }

        // Parent does not communicate on client socket.
        close(comm_socket);
    }

    close(welcome_socket);
    fprintf(stderr, "\nOk, I'm out.\n");
    return EXIT_SUCCESS;
}
