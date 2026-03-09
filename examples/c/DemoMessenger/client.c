/*
 * IPK
 *
 * Demonstration of a very plain SMTP client.
 *
 */

#include <arpa/inet.h>
#include <ctype.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#define SMTP_PORT "25"
#define EHLO "EHLO %s"
#define MAIL_FROM "MAIL FROM: <%s>"
#define RCPT_TO "RCPT TO: <%s>"
#define DATA "DATA"
#define QUIT "QUIT"
#define INPUT_BUFLEN 1024
#define ADDRESS_BUFLEN 128
#define SUBJECT_BUFLEN 128
#define MESSAGE_BUFLEN 1024
#define HOSTNAME_BUFLEN 1024

typedef enum
{
    STATUS_OK,
    STATUS_ERROR,
} Status;

typedef struct
{
    int socket_fd;
    FILE *in_stream;
    FILE *out_stream;
} SmtpConnection;

static void PrintUsage(const char *program_name)
{
    fprintf(stderr, "Usage: %s -s SMTP_SERVER\n", program_name);
}

static Status ParseArguments(int argc, char *argv[], const char **server_name)
{
    if (argc <= 1)
    {
        PrintUsage(argv[0]);
        return STATUS_ERROR;
    }

    int option = 0;
    while ((option = getopt(argc, argv, "s:")) != -1)
    {
        if (option == 's')
        {
            *server_name = optarg;
            continue;
        }

        PrintUsage(argv[0]);
        return STATUS_ERROR;
    }

    if (*server_name == NULL)
    {
        PrintUsage(argv[0]);
        return STATUS_ERROR;
    }

    return STATUS_OK;
}

static Status ConnectToServer(const char *server_name, SmtpConnection *connection)
{
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;

    struct addrinfo *results = NULL;
    int gai_status = getaddrinfo(server_name, SMTP_PORT, &hints, &results);
    if (gai_status != 0)
    {
        fprintf(stderr, "DNS error: %s\n", gai_strerror(gai_status));
        return STATUS_ERROR;
    }

    int socket_fd = -1;
    for (const struct addrinfo *it = results; it != NULL; it = it->ai_next)
    {
        socket_fd = socket(it->ai_family, it->ai_socktype, it->ai_protocol);
        if (socket_fd == -1)
        {
            continue;
        }

        if (connect(socket_fd, it->ai_addr, it->ai_addrlen) == 0)
        {
            break;
        }

        close(socket_fd);
        socket_fd = -1;
    }

    freeaddrinfo(results);

    if (socket_fd == -1)
    {
        perror("Could not connect to the server");
        return STATUS_ERROR;
    }

    // Use separate stream handles for read and write directions.
    int write_fd = dup(socket_fd);
    if (write_fd == -1)
    {
        perror("dup");
        close(socket_fd);
        return STATUS_ERROR;
    }

    FILE *in_stream = fdopen(socket_fd, "r");
    FILE *out_stream = fdopen(write_fd, "w");
    if (in_stream == NULL || out_stream == NULL)
    {
        perror("fdopen");
        if (in_stream != NULL)
        {
            fclose(in_stream);
        }
        else
        {
            close(socket_fd);
        }

        if (out_stream != NULL)
        {
            fclose(out_stream);
        }
        else
        {
            close(write_fd);
        }

        return STATUS_ERROR;
    }

    connection->socket_fd = socket_fd;
    connection->in_stream = in_stream;
    connection->out_stream = out_stream;
    return STATUS_OK;
}

static void CloseConnection(SmtpConnection *connection)
{
    if (connection->in_stream != NULL)
    {
        fclose(connection->in_stream);
        connection->in_stream = NULL;
    }

    if (connection->out_stream != NULL)
    {
        fclose(connection->out_stream);
        connection->out_stream = NULL;
    }

    if (connection->socket_fd >= 0)
    {
        connection->socket_fd = -1;
    }
}

/*
 * Reads SMTP reply and returns its numeric code.
 * Multiline replies start with "NNN-" and finish with "NNN " line.
 */
static int ReceiveSmtpReply(SmtpConnection *connection)
{
    char line[INPUT_BUFLEN] = {0};
    int code = 0;
    bool continuation = false;

    do
    {
        memset(line, 0, sizeof(line));
        if (fgets(line, sizeof(line), connection->in_stream) == NULL)
        {
            return -1;
        }

        printf("S:%s", line);

        if (code == 0 && isdigit((unsigned char)line[0]) && isdigit((unsigned char)line[1]) && isdigit((unsigned char)line[2]))
        {
            char code_text[4] = {line[0], line[1], line[2], '\0'};
            code = atoi(code_text);
        }

        continuation = strlen(line) >= 4 && line[3] == '-';
    } while (continuation);

    return code;
}

/*
 * Sends one SMTP command (with optional formatting parameters) and
 * returns status code from server reply.
 */
static int SendSmtpCommand(SmtpConnection *connection, const char *command_format, ...)
{
    va_list args;

    printf("C:");
    va_start(args, command_format);
    vprintf(command_format, args);
    va_end(args);
    printf("\r\n");

    va_start(args, command_format);
    vfprintf(connection->out_stream, command_format, args);
    va_end(args);
    fprintf(connection->out_stream, "\r\n");
    fflush(connection->out_stream);

    return ReceiveSmtpReply(connection);
}

static bool IsReplyExpected(int smtp_code, int expected_class)
{
    if (smtp_code < 0)
    {
        return false;
    }

    return (smtp_code / 100) == expected_class;
}

static Status ReadUserLine(const char *label, char *buffer, size_t max_size)
{
    printf("%s", label);
    if (fgets(buffer, max_size, stdin) == NULL)
    {
        return STATUS_ERROR;
    }

    size_t length = strlen(buffer);
    if (length > 0 && buffer[length - 1] == '\n')
    {
        buffer[length - 1] = '\0';
    }

    return STATUS_OK;
}

static Status RunSmtpSession(SmtpConnection *connection)
{
    char from[ADDRESS_BUFLEN] = {0};
    char recipient[ADDRESS_BUFLEN] = {0};
    char subject[SUBJECT_BUFLEN] = {0};
    char message[MESSAGE_BUFLEN] = {0};
    char hostname[HOSTNAME_BUFLEN] = {0};

    int smtp_reply_code = ReceiveSmtpReply(connection);
    if (!IsReplyExpected(smtp_reply_code, 2))
    {
        return STATUS_ERROR;
    }

    if (gethostname(hostname, sizeof(hostname) - 1) != 0)
    {
        strcpy(hostname, "localhost");
    }

    smtp_reply_code = SendSmtpCommand(connection, EHLO, hostname);
    if (!IsReplyExpected(smtp_reply_code, 2))
    {
        return STATUS_ERROR;
    }

    if (ReadUserLine("Mail from:", from, sizeof(from)) != STATUS_OK)
    {
        return STATUS_ERROR;
    }

    smtp_reply_code = SendSmtpCommand(connection, MAIL_FROM, from);
    if (!IsReplyExpected(smtp_reply_code, 2))
    {
        return STATUS_ERROR;
    }

    if (ReadUserLine("Recipient to:", recipient, sizeof(recipient)) != STATUS_OK)
    {
        return STATUS_ERROR;
    }

    smtp_reply_code = SendSmtpCommand(connection, RCPT_TO, recipient);
    if (!IsReplyExpected(smtp_reply_code, 2))
    {
        return STATUS_ERROR;
    }

    if (ReadUserLine("Subject:", subject, sizeof(subject)) != STATUS_OK)
    {
        return STATUS_ERROR;
    }

    if (ReadUserLine("Message:", message, sizeof(message)) != STATUS_OK)
    {
        return STATUS_ERROR;
    }

    smtp_reply_code = SendSmtpCommand(connection, DATA);
    if (!IsReplyExpected(smtp_reply_code, 3))
    {
        return STATUS_ERROR;
    }

    // Demo message body: Subject + blank line + one content line.
    fprintf(connection->out_stream, "Subject: %s\r\n", subject);
    fprintf(connection->out_stream, "\r\n");
    fflush(connection->out_stream);

    fprintf(connection->out_stream, "%s\r\n", message);
    // SMTP DATA ends with line containing only a dot.
    fprintf(connection->out_stream, ".\r\n");
    fflush(connection->out_stream);
    printf("C:Sending data...\n");

    smtp_reply_code = ReceiveSmtpReply(connection);
    if (!IsReplyExpected(smtp_reply_code, 2))
    {
        return STATUS_ERROR;
    }

    smtp_reply_code = SendSmtpCommand(connection, QUIT);
    if (!IsReplyExpected(smtp_reply_code, 2))
    {
        return STATUS_ERROR;
    }

    return STATUS_OK;
}

int main(int argc, char *argv[])
{
    const char *server_name = NULL;
    SmtpConnection connection = {
        .socket_fd = -1,
        .in_stream = NULL,
        .out_stream = NULL,
    };

    if (ParseArguments(argc, argv, &server_name) != STATUS_OK)
    {
        return EXIT_FAILURE;
    }

    if (ConnectToServer(server_name, &connection) != STATUS_OK)
    {
        return EXIT_FAILURE;
    }

    Status session_status = RunSmtpSession(&connection);
    shutdown(connection.socket_fd, SHUT_RDWR);
    CloseConnection(&connection);

    return session_status == STATUS_OK ? EXIT_SUCCESS : EXIT_FAILURE;
}
