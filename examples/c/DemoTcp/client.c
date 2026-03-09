/*
 * IPK.2023L
 *
 * Demonstration of trivial TCP client.
 *
 */

#include <arpa/inet.h>
#include <errno.h>
#include <limits.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

typedef enum
{
    STATUS_OK,
    STATUS_ERROR,
} Status;

typedef struct
{
    const char *server_hostname;
    const char *port_string;
} Config;

// Sending buffer size
#define SEND_BUFSIZE 1024

// Receive buffer size (>= 1) - does not really matter with TCP
#define RECEIVE_BUFSIZE 4
#define RECEIVE_TIMEOUT_SECONDS 2

// Terminate connection character
#define TERMINATE_CHAR '!'

// strtol enables strict numeric validation and catches malformed input.
static Status ParsePort(const char *raw_port)
{
    char *end_ptr = NULL;
    errno = 0;
    long parsed_port = strtol(raw_port, &end_ptr, 10);

    if (errno != 0 || end_ptr == raw_port || *end_ptr != '\0' || parsed_port < 0 || parsed_port > USHRT_MAX)
    {
        fprintf(stderr, "Port number out of range\n");
        return STATUS_ERROR;
    }

    return STATUS_OK;
}

static Status GetConfigFromCLArguments(int argc, const char *argv[], Config *config)
{
    if (argc != 3)
    {
        fprintf(stderr, "usage: %s <hostname> <port>\n", argv[0]);
        return STATUS_ERROR;
    }

    if (ParsePort(argv[2]) != STATUS_OK)
    {
        return STATUS_ERROR;
    }

    config->server_hostname = argv[1];
    config->port_string = argv[2];
    return STATUS_OK;
}

static Status GetAddrForDomain(const Config *config, struct addrinfo **server_info)
{
    // Resolve hostname to IPv4 + TCP endpoint.
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = 0;

    int status = getaddrinfo(config->server_hostname, config->port_string, &hints, server_info);
    if (status != 0 || *server_info == NULL || (*server_info)->ai_addr == NULL)
    {
        fprintf(stderr, "getaddrinfo: failed to resolve hostname!\n");
        return STATUS_ERROR;
    }

    return STATUS_OK;
}

static int CreateClientSocket(const struct addrinfo *server_info)
{
    int client_socket = socket(server_info->ai_family, server_info->ai_socktype, server_info->ai_protocol);
    if (client_socket == -1)
    {
        perror("Socket");
        return -1;
    }

    return client_socket;
}

static Status SetReceiveTimeout(int socket_fd, int seconds)
{
    // Prevent blocking forever if server never responds.
    struct timeval timeout = {
        .tv_sec = seconds,
        .tv_usec = 0,
    };

    if (setsockopt(socket_fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == -1)
    {
        perror("Setsockopt");
        return STATUS_ERROR;
    }

    return STATUS_OK;
}

static Status SendBufferFully(int socket_fd, const char *buffer, int length)
{
    int total_sent = 0;
    // TCP send can be partial; loop until all bytes are sent.
    while (total_sent != length)
    {
        int bytes_sent = send(socket_fd, buffer + total_sent, (size_t)(length - total_sent), 0);
        if (bytes_sent == -1)
        {
            perror("send");
            return STATUS_ERROR;
        }

        if (bytes_sent == 0)
        {
            fprintf(stderr, "No data has been sent to the server!\n");
            return STATUS_ERROR;
        }

        total_sent += bytes_sent;
    }

    return STATUS_OK;
}

static Status SendInputToServer(int client_socket)
{
    char send_buffer[SEND_BUFSIZE] = {0};
    bool terminate_char_found = false;

    printf("INFO: Connected to the server!\n");
    printf("Type your messages, terminate with '%c' or Control+D\n", TERMINATE_CHAR);

    while (!terminate_char_found)
    {
        // fgets reads at most SEND_BUFSIZE - 1 and appends '\0'.
        if (fgets(send_buffer, SEND_BUFSIZE, stdin) == NULL)
        {
            // EOF means user is done; emulate explicit terminator.
            send_buffer[0] = TERMINATE_CHAR;
            send_buffer[1] = '\0';
        }

        // '!' is local client terminator; it is not sent to server.
        char *terminate_character = strchr(send_buffer, TERMINATE_CHAR);
        if (terminate_character != NULL)
        {
            *terminate_character = '\0';
            terminate_char_found = true;
        }

        // Final chunk includes '\0' so server knows message is complete.
        int bytes_to_send = terminate_char_found ? (int)strlen(send_buffer) + 1 : (int)strlen(send_buffer);
        if (SendBufferFully(client_socket, send_buffer, bytes_to_send) != STATUS_OK)
        {
            return STATUS_ERROR;
        }
    }

    return STATUS_OK;
}

static void ReceiveServerResponse(int client_socket)
{
    char receive_buffer[RECEIVE_BUFSIZE] = {0};
    bool terminate_char_found = false;

    while (!terminate_char_found)
    {
        // TCP is stream-based; server response may arrive in multiple chunks.
        int received_bytes = recv(client_socket, receive_buffer, RECEIVE_BUFSIZE, 0);
        if (received_bytes == -1)
        {
            perror("recv");
            break;
        }

        // recv == 0 means server closed its side of the connection.
        if (received_bytes == 0)
        {
            fprintf(stderr, "Server closed the connection.\n");
            break;
        }

        for (int i = 0; i < received_bytes; i++)
        {
            printf("%c", receive_buffer[i]);
            if (receive_buffer[i] == '\0')
            {
                terminate_char_found = true;
                break;
            }
        }
    }
}

int main(int argc, const char *argv[])
{
    Config config;
    struct addrinfo *server_info = NULL;
    int client_socket = -1;

    if (GetConfigFromCLArguments(argc, argv, &config) != STATUS_OK)
    {
        return EXIT_FAILURE;
    }

    if (GetAddrForDomain(&config, &server_info) != STATUS_OK)
    {
        return EXIT_FAILURE;
    }

    client_socket = CreateClientSocket(server_info);
    if (client_socket == -1)
    {
        freeaddrinfo(server_info);
        return EXIT_FAILURE;
    }

    if (SetReceiveTimeout(client_socket, RECEIVE_TIMEOUT_SECONDS) != STATUS_OK)
    {
        close(client_socket);
        freeaddrinfo(server_info);
        return EXIT_FAILURE;
    }

    // Establish active TCP connection to server endpoint.
    if (connect(client_socket, server_info->ai_addr, server_info->ai_addrlen) == -1)
    {
        perror("Connect");
        close(client_socket);
        freeaddrinfo(server_info);
        return EXIT_FAILURE;
    }

    if (SendInputToServer(client_socket) != STATUS_OK)
    {
        close(client_socket);
        freeaddrinfo(server_info);
        return EXIT_FAILURE;
    }

    ReceiveServerResponse(client_socket);
    printf("Terminating ...\n");

    close(client_socket);
    freeaddrinfo(server_info);
    return EXIT_SUCCESS;
}
