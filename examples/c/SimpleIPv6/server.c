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

static int CreateWelcomeSocket(void)
{
    // IPv6 TCP listening socket.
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
    server_address.sin6_port = htons(SERVER_PORT);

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

static bool ShouldCloseConnection(const char *buffer, int received_bytes)
{
    // Keep original semantics: close when first four chars are "bye.".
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
        printf("INFO: New connection:\n");
        printf("INFO: Client address is %s\n", client_ip);
        printf("INFO: Client port is %d\n", ntohs(client_address->sin6_port));
    }
    else
    {
        strcpy(client_ip, "<unknown>");
    }

    (void)send(comm_socket, WELCOME_MSG, strlen(WELCOME_MSG), 0);

    for (;;)
    {
        // TCP stream may split logical messages across recv calls.
        int received_bytes = recv(comm_socket, buffer, BUFSIZE, 0);
        if (received_bytes > 0)
        {
            buffer[received_bytes] = '\0';
            printf("%s", buffer);

            if (ShouldCloseConnection(buffer, received_bytes))
            {
                break;
            }
        }
        else
        {
            // Error or peer closed the connection.
            if (received_bytes < 0)
            {
                perror("ERROR: recv");
            }
            break;
        }
    }

    printf("INFO: Connection to %s closed.\n", client_ip);
    close(comm_socket);
}

int main(void)
{
    int welcome_socket = CreateWelcomeSocket();
    if (welcome_socket < 0)
    {
        return EXIT_FAILURE;
    }

    printf("INFO: Server listening on port %d\n", SERVER_PORT);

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

        HandleClientSession(comm_socket, &client_address);
    }
}
