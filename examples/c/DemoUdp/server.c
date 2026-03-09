/*
 * IPK.2024
 *
 * Demonstration of trivial UDP server.
 *
 */

#include <arpa/inet.h>
#include <errno.h>
#include <limits.h>
#include <netinet/in.h>
#include <signal.h>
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
    STATUS_STOP,
} Status;

typedef struct
{
    int port_number;
} Config;

typedef struct
{
    size_t capacity;
    size_t size;
    char *buffer;
} DynamicBuffer;

// Message size
// MAX_MESSAGE_SIZE > 1472 generally undergoes IP fragmentation (the value depends on MTU of the path)
// MAX_MESSAGE_SIZE > 65,507 is unsendable on IPv4, sets errno to "Message too long" (limit of IPv4 header)
// MAX_MESSAGE_SIZE > 65,535 is unsendable on IPv6, sets errno to "Message too long" (limit of UDP header)
#define MAX_MESSAGE_SIZE 1024
#define RECEIVE_TIMEOUT_SECONDS 5

static volatile sig_atomic_t stop_requested = 0;

// Signal handlers must only do async-signal-safe work; here we only set a flag.
static void SigintHandler(int sig_num)
{
    (void)sig_num;
    stop_requested = 1;
}

static Status InstallSignalHandler(void)
{
    // Register Ctrl+C (SIGINT) so the main loop can terminate gracefully.
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_handler = SigintHandler;

    if (sigemptyset(&action.sa_mask) == -1)
    {
        perror("sigemptyset");
        return STATUS_ERROR;
    }

    if (sigaction(SIGINT, &action, NULL) == -1)
    {
        perror("sigaction");
        return STATUS_ERROR;
    }

    return STATUS_OK;
}

static Status ParsePort(const char *raw_port, int *port_number)
{
    // strtol provides robust validation (range + trailing characters).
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

static Status GetConfigFromCLArguments(int argc, const char *argv[], Config *config)
{
    if (argc != 2)
    {
        fprintf(stderr, "usage: %s <port>\n", argv[0]);
        return STATUS_ERROR;
    }

    return ParsePort(argv[1], &config->port_number);
}

static void InitBuffer(DynamicBuffer *dyn_buffer)
{
    dyn_buffer->buffer = NULL;
    dyn_buffer->capacity = 0;
    dyn_buffer->size = 0;
}

static void DestroyBuffer(DynamicBuffer *dyn_buffer)
{
    free(dyn_buffer->buffer);
    dyn_buffer->buffer = NULL;
    dyn_buffer->capacity = 0;
    dyn_buffer->size = 0;
}

static Status AddToBuffer(DynamicBuffer *dyn_buffer, const char *content, size_t length)
{
    // Grow buffer geometrically to reduce number of reallocations.
    if (dyn_buffer->size + length > dyn_buffer->capacity)
    {
        size_t new_capacity = dyn_buffer->capacity + (length * 3);
        char *new_buffer = realloc(dyn_buffer->buffer, new_capacity);
        if (new_buffer == NULL)
        {
            fprintf(stderr, "Realloc failed!\n");
            return STATUS_ERROR;
        }

        dyn_buffer->buffer = new_buffer;
        dyn_buffer->capacity = new_capacity;
    }

    memcpy(dyn_buffer->buffer + dyn_buffer->size, content, length);
    dyn_buffer->size += length;

    return STATUS_OK;
}

static Status SetReceiveTimeout(int socket_fd, int seconds)
{
    // SO_RCVTIMEO prevents infinite blocking when a partial message is sent.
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

static Status ReceiveMessage(int socket_fd,
                             DynamicBuffer *message,
                             struct sockaddr_in *client_addr,
                             socklen_t *client_len)
{
    char receive_buffer[MAX_MESSAGE_SIZE] = {0};
    bool terminate_char_found = false;

    while (!terminate_char_found && !stop_requested)
    {
        // UDP preserves datagram boundaries: each recvfrom reads one datagram.
        int received_bytes = recvfrom(socket_fd,
                                      receive_buffer,
                                      MAX_MESSAGE_SIZE,
                                      0,
                                      (struct sockaddr *)client_addr,
                                      client_len);

        if (received_bytes <= 0)
        {
            if (stop_requested || errno == EINTR)
            {
                return STATUS_STOP;
            }

            fprintf(stderr, "Client timeout!\n");
            break;
        }

        for (int i = 0; i < received_bytes; i++)
        {
            // '\0' marks logical end of message in this educational protocol.
            if (receive_buffer[i] == '\0')
            {
                received_bytes = i + 1;
                terminate_char_found = true;
                break;
            }
        }

        printf("Received %d bytes from %s:%d\n",
               received_bytes,
               inet_ntoa(client_addr->sin_addr),
               ntohs(client_addr->sin_port));

        if (AddToBuffer(message, receive_buffer, (size_t)received_bytes) != STATUS_OK)
        {
            return STATUS_ERROR;
        }

        if (!terminate_char_found && SetReceiveTimeout(socket_fd, RECEIVE_TIMEOUT_SECONDS) != STATUS_OK)
        {
            return STATUS_ERROR;
        }
    }

    return stop_requested ? STATUS_STOP : STATUS_OK;
}

static Status SendMessageBack(int socket_fd,
                              const DynamicBuffer *message,
                              const struct sockaddr_in *client_addr,
                              socklen_t client_len)
{
    int total_bytes_sent = 0;
    int total_bytes_to_send = (int)message->size;

    while (total_bytes_sent != total_bytes_to_send)
    {
        // Keep sending until the whole dynamic buffer is transmitted.
        int bytes_sent = sendto(socket_fd,
                                message->buffer + total_bytes_sent,
                                message->size - (size_t)total_bytes_sent,
                                0,
                                (const struct sockaddr *)client_addr,
                                client_len);

        if (bytes_sent == -1)
        {
            perror("sendto");
            return STATUS_ERROR;
        }

        total_bytes_sent += bytes_sent;
    }

    return STATUS_OK;
}

static int CreateServerSocket(int port_number)
{
    // IPv4 + UDP socket.
    int socket_fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (socket_fd == -1)
    {
        perror("Socket");
        return -1;
    }

    // Helpful during development when restarting the server quickly.
    int optval = 1;
    if (setsockopt(socket_fd, SOL_SOCKET, SO_REUSEADDR, &optval, sizeof(optval)) == -1)
    {
        perror("Setsockopt");
    }

    struct sockaddr_in server_address;
    memset(&server_address, 0, sizeof(server_address));
    server_address.sin_family = AF_INET;
    server_address.sin_addr.s_addr = INADDR_ANY;
    server_address.sin_port = htons((uint16_t)port_number);

    if (bind(socket_fd, (struct sockaddr *)&server_address, sizeof(server_address)) == -1)
    {
        perror("Bind");
        close(socket_fd);
        return -1;
    }

    return socket_fd;
}

int main(int argc, const char *argv[])
{
    Config config;
    DynamicBuffer message;
    int socket_fd = -1;
    const char *message_header = "--Your message--\n";
    size_t header_length = strlen(message_header);

    InitBuffer(&message);

    if (InstallSignalHandler() != STATUS_OK)
    {
        return EXIT_FAILURE;
    }

    if (GetConfigFromCLArguments(argc, argv, &config) != STATUS_OK)
    {
        return EXIT_FAILURE;
    }

    socket_fd = CreateServerSocket(config.port_number);
    if (socket_fd == -1)
    {
        return EXIT_FAILURE;
    }

    printf("INFO: Server listening on port %d\n", config.port_number);

    // This demo serves one client message at a time.
    while (!stop_requested)
    {
        struct sockaddr_in client_addr;
        socklen_t client_len = sizeof(client_addr);

        DestroyBuffer(&message);
        InitBuffer(&message);

        // Prefix echoed payload with a header so client output is clearer.
        if (AddToBuffer(&message, message_header, header_length) != STATUS_OK)
        {
            break;
        }

        Status receive_status = ReceiveMessage(socket_fd, &message, &client_addr, &client_len);
        if (receive_status == STATUS_ERROR)
        {
            break;
        }
        if (receive_status == STATUS_STOP)
        {
            break;
        }

        printf("--Message is complete--\n%s\n", message.buffer + header_length);

        if (SetReceiveTimeout(socket_fd, 0) != STATUS_OK)
        {
            break;
        }

        if (SendMessageBack(socket_fd, &message, &client_addr, client_len) != STATUS_OK)
        {
            break;
        }

        printf("INFO: Client served\n");
    }

    DestroyBuffer(&message);
    if (socket_fd != -1)
    {
        close(socket_fd);
    }
    fprintf(stderr, "\nOk, I'm out.\n");

    return EXIT_SUCCESS;
}
