/*
 * IPK.2024
 *
 * Demonstration of trivial UDP client.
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

// Message size
// MAX_MESSAGE_SIZE > 1472 generally undergoes IP fragmentation (the value depends on MTU of the path)
// MAX_MESSAGE_SIZE > 65,507 is unsendable on IPv4, sets errno to "Message too long" (limit of IPv4 header)
// MAX_MESSAGE_SIZE > 65,535 is unsendable on IPv6, sets errno to "Message too long" (limit of UDP header)
#define MAX_MESSAGE_SIZE 1024
#define RECEIVE_TIMEOUT_SECONDS 2
#define TERMINATE_CHAR '!'

static Status ParsePort(const char *raw_port)
{
    // strtol enables strict validation (numeric input only, full range check).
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
    // Resolve hostname to IPv4 UDP endpoint.
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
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
    // Avoid waiting forever if server does not respond.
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

static Status SendInputToServer(int client_socket, const struct addrinfo *server_info)
{
    char message_buffer[MAX_MESSAGE_SIZE] = {0};
    bool terminate_char_found = false;

    printf("Type your messages, terminate with '%c' or Control+D\n", TERMINATE_CHAR);

    while (!terminate_char_found)
    {
        // Read one line at a time; EOF behaves as terminate request.
        if (fgets(message_buffer, MAX_MESSAGE_SIZE, stdin) == NULL)
        {
            message_buffer[0] = TERMINATE_CHAR;
            message_buffer[1] = '\0';
        }

        // '!' marks the logical end of client message.
        char *terminate_character = strchr(message_buffer, TERMINATE_CHAR);
        if (terminate_character != NULL)
        {
            *terminate_character = '\0';
            terminate_char_found = true;
        }

        // Send terminating '\0' only in the final datagram.
        int message_length = terminate_char_found ? (int)strlen(message_buffer) + 1 : (int)strlen(message_buffer);
        int bytes_sent = sendto(client_socket,
                                message_buffer,
                                (size_t)message_length,
                                0,
                                server_info->ai_addr,
                                server_info->ai_addrlen);
        if (bytes_sent == -1)
        {
            perror("Sendto");
            return STATUS_ERROR;
        }
    }

    return STATUS_OK;
}

static void PrintServerResponse(int client_socket)
{
    char message_buffer[MAX_MESSAGE_SIZE] = {0};
    struct sockaddr_storage server_addr;
    socklen_t server_len = sizeof(server_addr);
    bool terminate_char_found = false;

    while (!terminate_char_found)
    {
        // Server may respond in multiple UDP datagrams; print until '\0' appears.
        int received_bytes = recvfrom(client_socket,
                                      message_buffer,
                                      MAX_MESSAGE_SIZE,
                                      0,
                                      (struct sockaddr *)&server_addr,
                                      &server_len);
        if (received_bytes <= 0)
        {
            fprintf(stderr, "Server timeout!\n");
            break;
        }

        for (int i = 0; i < received_bytes; i++)
        {
            printf("%c", message_buffer[i]);
            if (message_buffer[i] == '\0')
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
        freeaddrinfo(server_info);
        close(client_socket);
        return EXIT_FAILURE;
    }

    if (SendInputToServer(client_socket, server_info) != STATUS_OK)
    {
        freeaddrinfo(server_info);
        close(client_socket);
        return EXIT_FAILURE;
    }

    // Address info is no longer needed after sending.
    freeaddrinfo(server_info);
    PrintServerResponse(client_socket);

    printf("Terminating ...\n");
    close(client_socket);

    return EXIT_SUCCESS;
}
