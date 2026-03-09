/*
 * IPK.2023L
 *
 * Demonstration of trivial TCP server.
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

// Receive buffer size (>= 1)
#define RECEIVE_BUFSIZE 8
#define LISTEN_BACKLOG 1

static volatile sig_atomic_t stop_requested = 0;

// Signal handler sets only a flag; cleanup is done in normal control flow.
static void SigintHandler(int sig_num)
{
    (void)sig_num;
    stop_requested = 1;
}

static Status InstallSignalHandler(void)
{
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

// strtol performs strict numeric validation of CLI port argument.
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
    // Grow by factor-like strategy to reduce realloc calls.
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

static int CreateWelcomeSocket(int port_number)
{
    // 1) Create TCP socket (IPv4).
    int welcome_socket = socket(AF_INET, SOCK_STREAM, 0);
    if (welcome_socket == -1)
    {
        perror("Socket");
        return -1;
    }

    // 2) Allow quick restart on the same port during debugging.
    int optval = 1;
    if (setsockopt(welcome_socket, SOL_SOCKET, SO_REUSEADDR, &optval, sizeof(optval)) == -1)
    {
        perror("Setsockopt");
    }

    // 3) Bind socket to all local interfaces on requested port.
    struct sockaddr_in server_address;
    memset(&server_address, 0, sizeof(server_address));
    server_address.sin_family = AF_INET;
    server_address.sin_addr.s_addr = INADDR_ANY;
    server_address.sin_port = htons((uint16_t)port_number);

    if (bind(welcome_socket, (struct sockaddr *)&server_address, sizeof(server_address)) == -1)
    {
        perror("Bind");
        close(welcome_socket);
        return -1;
    }

    // 4) Switch socket to passive mode for incoming connections.
    if (listen(welcome_socket, LISTEN_BACKLOG) == -1)
    {
        perror("Listen");
        close(welcome_socket);
        return -1;
    }

    return welcome_socket;
}

static Status ReceiveMessage(int comm_socket, DynamicBuffer *message)
{
    char receive_buffer[RECEIVE_BUFSIZE] = {0};
    bool terminate_char_found = false;

    while (!terminate_char_found && !stop_requested)
    {
        // TCP is a stream; one recv can return any number of bytes.
        int received_bytes = recv(comm_socket, receive_buffer, RECEIVE_BUFSIZE, 0);
        if (received_bytes == -1)
        {
            perror("recv");
            return STATUS_ERROR;
        }

        // recv == 0 means peer performed an orderly shutdown.
        if (received_bytes == 0)
        {
            fprintf(stderr, "Client closed connection before terminator was received.\n");
            break;
        }

        // This demo treats '\0' as end-of-message marker.
        for (int i = 0; i < received_bytes; i++)
        {
            if (receive_buffer[i] == '\0')
            {
                received_bytes = i + 1;
                terminate_char_found = true;
                break;
            }
        }

        printf("Received %d bytes\n", received_bytes);
        if (AddToBuffer(message, receive_buffer, (size_t)received_bytes) != STATUS_OK)
        {
            return STATUS_ERROR;
        }
    }

    return stop_requested ? STATUS_STOP : STATUS_OK;
}

static Status SendMessageBack(int comm_socket, const DynamicBuffer *message)
{
    int total_bytes_sent = 0;
    int total_bytes_to_send = (int)message->size;

    // TCP send can be partial, so keep sending until all bytes are written.
    while (total_bytes_sent != total_bytes_to_send)
    {
        int bytes_sent = send(comm_socket,
                              message->buffer + total_bytes_sent,
                              message->size - (size_t)total_bytes_sent,
                              0);
        if (bytes_sent == -1)
        {
            perror("send");
            return STATUS_ERROR;
        }

        if (bytes_sent == 0)
        {
            fprintf(stderr, "No data has been sent to the client!\n");
            return STATUS_ERROR;
        }

        total_bytes_sent += bytes_sent;
    }

    return STATUS_OK;
}

int main(int argc, const char *argv[])
{
    Config config;
    DynamicBuffer message;
    int welcome_socket = -1;
    int comm_socket = -1;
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

    welcome_socket = CreateWelcomeSocket(config.port_number);
    if (welcome_socket == -1)
    {
        return EXIT_FAILURE;
    }

    printf("INFO: Server listening on port %d\n", config.port_number);
    printf("INFO: Receive buffer size: %d\n", RECEIVE_BUFSIZE);

    while (!stop_requested)
    {
        struct sockaddr_in client_addr;
        socklen_t client_len = sizeof(client_addr);

        // accept creates a dedicated communication socket for one client.
        comm_socket = accept(welcome_socket, (struct sockaddr *)&client_addr, &client_len);
        if (comm_socket == -1)
        {
            if (stop_requested || errno == EINTR)
            {
                break;
            }
            perror("Accept");
            continue;
        }

        DestroyBuffer(&message);
        InitBuffer(&message);

        if (AddToBuffer(&message, message_header, header_length) != STATUS_OK)
        {
            close(comm_socket);
            break;
        }

        printf("INFO: Client connected: %s:%d\n",
               inet_ntoa(client_addr.sin_addr),
               ntohs(client_addr.sin_port));

        Status receive_status = ReceiveMessage(comm_socket, &message);
        if (receive_status == STATUS_ERROR)
        {
            close(comm_socket);
            break;
        }

        // Echo response only when a full message was received.
        if (receive_status == STATUS_OK)
        {
            printf("--Message is complete--\n%s\n", message.buffer + header_length);
            if (SendMessageBack(comm_socket, &message) != STATUS_OK)
            {
                close(comm_socket);
                break;
            }
        }

        close(comm_socket);
        comm_socket = -1;
        printf("INFO: Client disconnected\n");
    }

    // Cleanup order: client socket -> welcome socket -> dynamic memory.
    if (comm_socket != -1)
    {
        close(comm_socket);
    }
    if (welcome_socket != -1)
    {
        close(welcome_socket);
    }
    DestroyBuffer(&message);

    fprintf(stderr, "\nOk, I'm out.\n");
    return EXIT_SUCCESS;
}
