#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <time.h>
#include <errno.h>

#define MAX_CLIENTS     32
#define BUFFER_SIZE     1024
#define USERNAME_SIZE   64
#define INACTIVITY_SECS 60

typedef enum {
    STATUS_ACTIVE   = 0,
    STATUS_BUSY     = 1,
    STATUS_INACTIVE = 2
} UserStatus;

typedef struct {
    int       socket;
    char      username[USERNAME_SIZE];
    char      ip[INET_ADDRSTRLEN];
    UserStatus status;
    time_t    last_activity;
    int       active;
} Client;

static Client         clients[MAX_CLIENTS];
static pthread_mutex_t clients_mutex = PTHREAD_MUTEX_INITIALIZER;

static const char *status_str(UserStatus s) {
    switch (s) {
        case STATUS_ACTIVE:   return "ACTIVO";
        case STATUS_BUSY:     return "OCUPADO";
        case STATUS_INACTIVE: return "INACTIVO";
        default:              return "ACTIVO";
    }
}

static UserStatus status_from_str(const char *s) {
    if (strcmp(s, "OCUPADO")   == 0) return STATUS_BUSY;
    if (strcmp(s, "INACTIVO")  == 0) return STATUS_INACTIVE;
    return STATUS_ACTIVE;
}

static void send_msg(int socket, const char *msg) {
    send(socket, msg, strlen(msg), 0);
}

static int find_slot(void) {
    for (int i = 0; i < MAX_CLIENTS; i++)
        if (!clients[i].active) return i;
    return -1;
}

static int username_exists(const char *username) {
    for (int i = 0; i < MAX_CLIENTS; i++)
        if (clients[i].active && strcmp(clients[i].username, username) == 0)
            return 1;
    return 0;
}

static int ip_exists(const char *ip) {
    for (int i = 0; i < MAX_CLIENTS; i++)
        if (clients[i].active && strcmp(clients[i].ip, ip) == 0)
            return 1;
    return 0;
}

static void remove_client(int slot) {
    close(clients[slot].socket);
    clients[slot].active = 0;
    memset(clients[slot].username, 0, USERNAME_SIZE);
    memset(clients[slot].ip, 0, INET_ADDRSTRLEN);
}

static void handle_register(int slot, const char *username, const char *ip) {
    pthread_mutex_lock(&clients_mutex);

    if (username_exists(username) || ip_exists(ip)) {
        pthread_mutex_unlock(&clients_mutex);
        send_msg(clients[slot].socket, "ERROR|401|Nombre de usuario o dirección IP ya registrados\n");
        remove_client(slot);
        return;
    }

    strncpy(clients[slot].username, username, USERNAME_SIZE - 1);
    /* Nota: la IP ya fue almacenada en clients[slot].ip durante accept(),
       no se vuelve a copiar aquí para evitar strncpy sobre sí mismo (UB). */
    clients[slot].status        = STATUS_ACTIVE;
    clients[slot].last_activity = time(NULL);
    clients[slot].active        = 1;

    pthread_mutex_unlock(&clients_mutex);

    send_msg(clients[slot].socket, "OK|201|Registro exitoso\n");
    printf("[+] Usuario registrado: %s (%s)\n", username, ip);
}

static void handle_list(int slot) {
    char buf[BUFFER_SIZE];
    char tmp[128];

    snprintf(buf, sizeof(buf), "LIST_RESP");

    pthread_mutex_lock(&clients_mutex);
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (clients[i].active) {
            snprintf(tmp, sizeof(tmp), "|%s:%s", clients[i].username, status_str(clients[i].status));
            strncat(buf, tmp, sizeof(buf) - strlen(buf) - 1);
        }
    }
    pthread_mutex_unlock(&clients_mutex);

    strncat(buf, "\n", sizeof(buf) - strlen(buf) - 1);
    send_msg(clients[slot].socket, buf);
}

static void handle_whois(int slot, const char *target) {
    char buf[BUFFER_SIZE];

    pthread_mutex_lock(&clients_mutex);
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (clients[i].active && strcmp(clients[i].username, target) == 0) {
            snprintf(buf, sizeof(buf), "WHOIS_RESP|%s|%s|%s\n",
                     clients[i].username, clients[i].ip, status_str(clients[i].status));
            pthread_mutex_unlock(&clients_mutex);
            send_msg(clients[slot].socket, buf);
            return;
        }
    }
    pthread_mutex_unlock(&clients_mutex);

    send_msg(clients[slot].socket, "ERROR|404|Usuario no encontrado\n");
}

static void handle_status(int slot, const char *new_status) {
    pthread_mutex_lock(&clients_mutex);
    clients[slot].status = status_from_str(new_status);
    char name[USERNAME_SIZE];
    strncpy(name, clients[slot].username, USERNAME_SIZE - 1);
    pthread_mutex_unlock(&clients_mutex);

    send_msg(clients[slot].socket, "OK|200|Status actualizado\n");
    printf("[~] %s cambio status a %s\n", name, new_status);
}

static void handle_broadcast(int slot, const char *message) {
    char buf[BUFFER_SIZE];

    pthread_mutex_lock(&clients_mutex);
    snprintf(buf, sizeof(buf), "MSG|%s|%s\n", clients[slot].username, message);
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (clients[i].active && i != slot)
            send_msg(clients[i].socket, buf);
    }
    pthread_mutex_unlock(&clients_mutex);

    send_msg(clients[slot].socket, "OK|200|Mensaje enviado\n");
}

static void handle_direct(int slot, const char *dest, const char *message) {
    char buf[BUFFER_SIZE];

    pthread_mutex_lock(&clients_mutex);
    snprintf(buf, sizeof(buf), "MSG|%s|%s\n", clients[slot].username, message);
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (clients[i].active && strcmp(clients[i].username, dest) == 0) {
            send_msg(clients[i].socket, buf);
            pthread_mutex_unlock(&clients_mutex);
            send_msg(clients[slot].socket, "OK|200|Mensaje enviado\n");
            return;
        }
    }
    pthread_mutex_unlock(&clients_mutex);

    send_msg(clients[slot].socket, "ERROR|404|Usuario no encontrado\n");
}

static void handle_disconnect(int slot, const char *username) {
    printf("[-] Usuario desconectado: %s\n", username);
    pthread_mutex_lock(&clients_mutex);
    remove_client(slot);
    pthread_mutex_unlock(&clients_mutex);
}

static void process_message(int slot, char *buf) {
    char tmp[BUFFER_SIZE];
    strncpy(tmp, buf, BUFFER_SIZE - 1);

    char *type = strtok(tmp, "|\n");
    if (!type) return;

    pthread_mutex_lock(&clients_mutex);
    clients[slot].last_activity = time(NULL);
    pthread_mutex_unlock(&clients_mutex);

    if (strcmp(type, "REGISTER") == 0) {
        char *username = strtok(NULL, "|\n");
        if (username) handle_register(slot, username, clients[slot].ip);

    } else if (strcmp(type, "DISCONNECT") == 0) {
        char *username = strtok(NULL, "|\n");
        if (username) handle_disconnect(slot, username);

    } else if (strcmp(type, "LIST") == 0) {
        handle_list(slot);

    } else if (strcmp(type, "WHOIS") == 0) {
        char *target = strtok(NULL, "|\n");
        if (target) handle_whois(slot, target);

    } else if (strcmp(type, "STATUS") == 0) {
        strtok(NULL, "|\n"); // Ignorar usuario enviado por cliente
        char *new_status = strtok(NULL, "|\n");
        if (new_status) handle_status(slot, new_status);

    } else if (strcmp(type, "BROADCAST") == 0) {
        strtok(NULL, "|\n"); // Ignorar origen enviado por cliente
        char *message = strtok(NULL, "\n");
        if (message) handle_broadcast(slot, message);

    } else if (strcmp(type, "DIRECT") == 0) {
        strtok(NULL, "|\n"); // Ignorar origen enviado por cliente
        char *dest    = strtok(NULL, "|\n");
        char *message = strtok(NULL, "\n");
        if (dest && message) handle_direct(slot, dest, message);

    } else {
        send_msg(clients[slot].socket, "ERROR|400|Tipo de mensaje desconocido\n");
    }
}

static void *client_thread(void *arg) {
    int slot = *(int *)arg;
    free(arg);

    char buf[BUFFER_SIZE];
    int  buf_len = 0;

    while (1) {
        int bytes = recv(clients[slot].socket, buf + buf_len, BUFFER_SIZE - buf_len - 1, 0);

        if (bytes <= 0) {
            pthread_mutex_lock(&clients_mutex);
            if (clients[slot].active) {
                printf("[-] Desconexion abrupta: %s\n", clients[slot].username);
                remove_client(slot);
            }
            pthread_mutex_unlock(&clients_mutex);
            break;
        }

        buf_len += bytes;
        buf[buf_len] = '\0';

        char *line_start = buf;
        char *newline;
        while ((newline = strchr(line_start, '\n')) != NULL) {
            *newline = '\0';
            if (strlen(line_start) > 0) {
                process_message(slot, line_start);
            }
            line_start = newline + 1;
        }

        // Desplazar fragmentos incompletos al inicio del buffer
        int consumed = line_start - buf;
        if (consumed > 0) {
            memmove(buf, line_start, buf_len - consumed + 1);
            buf_len -= consumed;
        }

        pthread_mutex_lock(&clients_mutex);
        int still_active = clients[slot].active;
        pthread_mutex_unlock(&clients_mutex);

        if (!still_active) break;
    }

    return NULL;
}

static void *inactivity_thread(void *arg) {
    (void)arg;

    while (1) {
        sleep(10);
        time_t now = time(NULL);

        pthread_mutex_lock(&clients_mutex);
        for (int i = 0; i < MAX_CLIENTS; i++) {
            if (clients[i].active &&
                clients[i].status != STATUS_INACTIVE &&
                difftime(now, clients[i].last_activity) >= INACTIVITY_SECS) {
                clients[i].status = STATUS_INACTIVE;
                printf("[~] %s marcado como INACTIVO\n", clients[i].username);
            }
        }
        pthread_mutex_unlock(&clients_mutex);
    }

    return NULL;
}

static void print_server_ip(int port) {
    char hostname[256];
    gethostname(hostname, sizeof(hostname));

    struct addrinfo hints, *res;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family   = AF_INET;
    hints.ai_socktype = SOCK_STREAM;

    if (getaddrinfo(hostname, NULL, &hints, &res) == 0) {
        struct sockaddr_in *addr = (struct sockaddr_in *)res->ai_addr;
        char ip[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &addr->sin_addr, ip, sizeof(ip));
        printf("Servidor iniciado en %s:%d\n", ip, port);
        freeaddrinfo(res);
    } else {
        printf("Servidor iniciado en puerto %d (no se pudo obtener IP)\n", port);
    }
}

int main(int argc, char *argv[]) {
    if (argc != 2) {
        fprintf(stderr, "Uso: %s <puerto>\n", argv[0]);
        return 1;
    }

    int port = atoi(argv[1]);
    if (port <= 0 || port > 65535) {
        fprintf(stderr, "Puerto invalido.\n");
        return 1;
    }

    memset(clients, 0, sizeof(clients));

    int server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd < 0) {
        perror("socket");
        return 1;
    }

    int opt = 1;
    setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port        = htons(port);

    if (bind(server_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind");
        close(server_fd);
        return 1;
    }

    if (listen(server_fd, 8) < 0) {
        perror("listen");
        close(server_fd);
        return 1;
    }

    print_server_ip(port);

    pthread_t inact_tid;
    pthread_create(&inact_tid, NULL, inactivity_thread, NULL);
    pthread_detach(inact_tid);

    while (1) {
        struct sockaddr_in client_addr;
        socklen_t client_len = sizeof(client_addr);

        int client_fd = accept(server_fd, (struct sockaddr *)&client_addr, &client_len);
        if (client_fd < 0) {
            perror("accept");
            continue;
        }

        char client_ip[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &client_addr.sin_addr, client_ip, sizeof(client_ip));

        pthread_mutex_lock(&clients_mutex);
        int slot = find_slot();

        if (slot < 0) {
            pthread_mutex_unlock(&clients_mutex);
            send_msg(client_fd, "ERROR|500|Servidor lleno\n");
            close(client_fd);
            printf("[!] Conexion rechazada, servidor lleno (%s)\n", client_ip);
            continue;
        }

        clients[slot].socket = client_fd;
        strncpy(clients[slot].ip, client_ip, INET_ADDRSTRLEN - 1);
        clients[slot].active = 0;
        pthread_mutex_unlock(&clients_mutex);

        int *slot_ptr = malloc(sizeof(int));
        *slot_ptr = slot;

        pthread_t tid;
        pthread_create(&tid, NULL, client_thread, slot_ptr);
        pthread_detach(tid);
    }

    close(server_fd);
    return 0;
}
