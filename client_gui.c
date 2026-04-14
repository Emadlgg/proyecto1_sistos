#define _DEFAULT_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <unistd.h>
#include "raylib.h"

#define SCREEN_WIDTH  900
#define SCREEN_HEIGHT 600
#define MAX_MESSAGES  19
#define MSG_SIZE      256
#define INPUT_SIZE    128
#define BUFFER_SIZE   1024
#define PACKET_SIZE   (INPUT_SIZE + 128)

typedef struct {
    char text[MSG_SIZE];
    Color color;
} ChatMessage;

static int g_socket = -1;
static char g_username[64];
static volatile bool g_running = true;

static ChatMessage g_history[MAX_MESSAGES];
static int g_msg_count = 0;
static pthread_mutex_t g_chat_mutex = PTHREAD_MUTEX_INITIALIZER;

static char g_input_buffer[INPUT_SIZE] = { 0 };
static int g_input_len = 0;

void sanitize_input(char *s) {
    for (; *s; s++) if (*s == '|') *s = ' ';
}

void AddChatMessage(const char* text, Color color) {
    pthread_mutex_lock(&g_chat_mutex);
    if (g_msg_count < MAX_MESSAGES) {
        strncpy(g_history[g_msg_count].text, text, MSG_SIZE - 1);
        g_history[g_msg_count].color = color;
        g_msg_count++;
    } else {
        for (int i = 0; i < MAX_MESSAGES - 1; i++) g_history[i] = g_history[i + 1];
        strncpy(g_history[MAX_MESSAGES - 1].text, text, MSG_SIZE - 1);
        g_history[MAX_MESSAGES - 1].color = color;
    }
    pthread_mutex_unlock(&g_chat_mutex);
}

static void net_send(const char *msg) {
    if (g_socket != -1) send(g_socket, msg, strlen(msg), 0);
}

static void process_server_message_gui(char *msg) {
    char tmp[BUFFER_SIZE];
    strncpy(tmp, msg, BUFFER_SIZE - 1);
    char *saveptr = NULL;
    char *type = strtok_r(tmp, "|", &saveptr);
    if (!type) return;

    if (strcmp(type, "MSG") == 0) {
        char *origin = strtok_r(NULL, "|", &saveptr);
        // saveptr apunta al inicio del mensaje tras el segundo '|'
        if (origin && saveptr) {
            char display[MSG_SIZE];
            snprintf(display, sizeof(display), "[%s]: %s", origin, saveptr);
            AddChatMessage(display, RAYWHITE);
        }
    } else if (strcmp(type, "OK") == 0) {
        strtok_r(NULL, "|", &saveptr); // Saltar codigo
        if (saveptr) AddChatMessage(saveptr, SKYBLUE);
    } else if (strcmp(type, "ERROR") == 0) {
        char *code_str = strtok_r(NULL, "|", &saveptr);
        int code = code_str ? atoi(code_str) : 0;
        Color err_color = (code >= 500) ? RED : ORANGE;
        if (saveptr) AddChatMessage(saveptr, err_color);
    } else if (strcmp(type, "LIST_RESP") == 0) {
        AddChatMessage("--- Usuarios Conectados ---", GOLD);
        char *user_info = strtok_r(NULL, "|", &saveptr);
        while (user_info) {
            char display[MSG_SIZE];
            char *colon = strchr(user_info, ':');
            if (colon) {
                *colon = '\0';
                snprintf(display, sizeof(display), "  - %s (%s)", user_info, colon + 1);
            } else {
                snprintf(display, sizeof(display), "  - %s", user_info);
            }
            AddChatMessage(display, GOLD);
            user_info = strtok_r(NULL, "|", &saveptr);
        }
    } else if (strcmp(type, "WHOIS_RESP") == 0) {
        char *user = strtok_r(NULL, "|", &saveptr);
        char *ip = strtok_r(NULL, "|", &saveptr);
        char *status = strtok_r(NULL, "|", &saveptr);
        if (user && ip && status) {
            char display[MSG_SIZE];
            snprintf(display, sizeof(display), "[INFO] %s | IP: %s | Status: %s", user, ip, status);
            AddChatMessage(display, GREEN);
        }
    }
}

static void *gui_receiver_thread(void *arg) {
    char buf[BUFFER_SIZE];
    int buf_len = 0;
    while (g_running) {
        int bytes = recv(g_socket, buf + buf_len, BUFFER_SIZE - buf_len - 1, 0);
        if (bytes <= 0) {
            AddChatMessage("[SISTEMA]: Conexion perdida con el servidor", RED);
            g_running = false;
            break;
        }
        buf_len += bytes;
        buf[buf_len] = '\0';
        
        char *line_start = buf;
        char *newline;
        while ((newline = strchr(line_start, '\n')) != NULL) {
            *newline = '\0';
            if (strlen(line_start) > 0) process_server_message_gui(line_start);
            line_start = newline + 1;
        }
        int consumed = line_start - buf;
        if (consumed > 0) {
            memmove(buf, line_start, buf_len - consumed + 1);
            buf_len -= consumed;
        }
    }
    return NULL;
}


int main(int argc, char *argv[]) {
    if (argc != 4) {
        fprintf(stderr, "Uso: %s <usuario> <IP> <puerto>\n", argv[0]);
        return 1;
    }
strncpy(g_username, argv[1], 63);
sanitize_input(g_username);

const char *server_ip = argv[2];
int port = atoi(argv[3]);

g_socket = socket(AF_INET, SOCK_STREAM, 0);
struct sockaddr_in addr;
memset(&addr, 0, sizeof(addr));
addr.sin_family = AF_INET;
addr.sin_port = htons(port);

if (inet_pton(AF_INET, server_ip, &addr.sin_addr) <= 0) {
    fprintf(stderr, "[ERROR] IP invalida\n");
    return 1;
}

if (connect(g_socket, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
    perror("[ERROR] No se pudo conectar al servidor");
    return 1;
}

char reg[128];
snprintf(reg, sizeof(reg), "REGISTER|%s\n", g_username);
send(g_socket, reg, strlen(reg), 0);


char resp[BUFFER_SIZE];
int total_bytes = 0;
memset(resp, 0, BUFFER_SIZE);
while (total_bytes < BUFFER_SIZE - 1) {
    int b = recv(g_socket, resp + total_bytes, 1, 0); 
    if (b <= 0) break;
    if (resp[total_bytes] == '\n') {
        resp[total_bytes] = '\0';
        break;
    }
    total_bytes++;
}

if (strstr(resp, "OK|201") == NULL) {
    fprintf(stderr, "[ERROR] Registro fallido o duplicado: %s\n", resp);
    close(g_socket);
    return 1;
}
    pthread_t tid;
    pthread_create(&tid, NULL, gui_receiver_thread, NULL);
    pthread_detach(tid);

    InitWindow(SCREEN_WIDTH, SCREEN_HEIGHT, "Proyecto 01 - Chat Multithread GUI");
    SetTargetFPS(60);

    while (!WindowShouldClose() && g_running) {
        int key = GetCharPressed();
        while (key > 0) {
            if ((key >= 32) && (key <= 125) && (g_input_len < INPUT_SIZE - 1)) {
                g_input_buffer[g_input_len++] = (char)key;
                g_input_buffer[g_input_len] = '\0';
            }
            key = GetCharPressed();
        }
        if (IsKeyPressed(KEY_BACKSPACE) && g_input_len > 0) g_input_buffer[--g_input_len] = '\0';

        if (IsKeyPressed(KEY_ENTER) && g_input_len > 0) {
            char packet[PACKET_SIZE];
            sanitize_input(g_input_buffer);

            if (g_input_buffer[0] == '/') {
                if (strncmp(g_input_buffer, "/all ", 5) == 0) {
                    snprintf(packet, sizeof(packet), "BROADCAST|%s|%s\n", g_username, g_input_buffer + 5);
                    net_send(packet);
                } else if (strncmp(g_input_buffer, "/msg ", 5) == 0) {
                    char *rest = g_input_buffer + 5;
                    char *space = strchr(rest, ' ');
                    if (space) {
                        *space = '\0';
                        snprintf(packet, sizeof(packet), "DIRECT|%s|%s|%s\n", g_username, rest, space + 1);
                        net_send(packet);
                    }
                } else if (strncmp(g_input_buffer, "/status ", 8) == 0) {
                    snprintf(packet, sizeof(packet), "STATUS|%s|%s\n", g_username, g_input_buffer + 8);
                    net_send(packet);
                } else if (strcmp(g_input_buffer, "/list") == 0) {
                    net_send("LIST\n");
                } else if (strncmp(g_input_buffer, "/whois ", 7) == 0) {
                    snprintf(packet, sizeof(packet), "WHOIS|%s\n", g_input_buffer + 7);
                    net_send(packet);
                } else if (strcmp(g_input_buffer, "/exit") == 0) {
                    snprintf(packet, sizeof(packet), "DISCONNECT|%s\n", g_username);
                    net_send(packet);
                    g_running = false;
                }
            } else {
                AddChatMessage("[LOCAL]: Usa comandos /all, /msg, /status, /list o /exit", ORANGE);
            }
            memset(g_input_buffer, 0, INPUT_SIZE);
            g_input_len = 0;
        }

        BeginDrawing();
            ClearBackground(DARKGRAY);
            
            DrawRectangle(20, 20, SCREEN_WIDTH - 40, SCREEN_HEIGHT - 100, BLACK);
            DrawRectangleLines(20, 20, SCREEN_WIDTH - 40, SCREEN_HEIGHT - 100, LIGHTGRAY);

            pthread_mutex_lock(&g_chat_mutex);
            for (int i = 0; i < g_msg_count; i++) {
                DrawText(g_history[i].text, 40, 40 + (i * 25), 20, g_history[i].color);
            }
            pthread_mutex_unlock(&g_chat_mutex);

            DrawRectangle(20, SCREEN_HEIGHT - 60, SCREEN_WIDTH - 40, 40, RAYWHITE);
            DrawText(g_input_buffer, 30, SCREEN_HEIGHT - 50, 20, BLACK);
            
            if (((int)(GetTime() * 2) % 2) == 0) {
                DrawRectangle(30 + MeasureText(g_input_buffer, 20), SCREEN_HEIGHT - 50, 10, 20, DARKGRAY);
            }
        EndDrawing();
    }

    CloseWindow();
    if (g_socket != -1) close(g_socket);
    return 0;
}
