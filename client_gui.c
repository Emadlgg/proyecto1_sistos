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
#define MAX_MESSAGES  18
#define MSG_SIZE      256
#define INPUT_SIZE    128
#define BUFFER_SIZE   1024
#define PACKET_SIZE   (INPUT_SIZE + 128)

#define MAX_SESSIONS  10

typedef struct {
    char text[MSG_SIZE];
    Color color;
} ChatMessage;

typedef struct {
    char name[64];
    ChatMessage history[MAX_MESSAGES];
    int msg_count;
    bool has_unread;
    bool active;
} ChatSession;

static int g_socket = -1;
static char g_username[64];
static volatile bool g_running = true;

static ChatSession g_sessions[MAX_SESSIONS];
static int g_current_session = 0; // 0 siempre es GENERAL
static pthread_mutex_t g_chat_mutex = PTHREAD_MUTEX_INITIALIZER;

static char g_input_buffer[INPUT_SIZE] = { 0 };
static int g_input_len = 0;

void sanitize_input(char *s) {
    for (; *s; s++) if (*s == '|') *s = ' ';
}

// Busca una sesion por nombre, retorna el indice o -1 si no existe
int FindSession(const char *name) {
    for (int i = 0; i < MAX_SESSIONS; i++) {
        if (g_sessions[i].active && strcmp(g_sessions[i].name, name) == 0) return i;
    }
    return -1;
}

// Crea una nueva sesion, retorna el indice o -1 si esta lleno
int CreateSession(const char *name) {
    int idx = FindSession(name);
    if (idx != -1) return idx;

    for (int i = 0; i < MAX_SESSIONS; i++) {
        if (!g_sessions[i].active) {
            strncpy(g_sessions[i].name, name, 63);
            g_sessions[i].msg_count = 0;
            g_sessions[i].has_unread = false;
            g_sessions[i].active = true;
            return i;
        }
    }
    return -1;
}

void AddChatMessage(int session_idx, const char* text, Color color) {
    if (session_idx < 0 || session_idx >= MAX_SESSIONS || !g_sessions[session_idx].active) return;

    pthread_mutex_lock(&g_chat_mutex);
    ChatSession *s = &g_sessions[session_idx];
    
    if (session_idx != g_current_session) s->has_unread = true;

    if (s->msg_count < MAX_MESSAGES) {
        strncpy(s->history[s->msg_count].text, text, MSG_SIZE - 1);
        s->history[s->msg_count].color = color;
        s->msg_count++;
    } else {
        for (int i = 0; i < MAX_MESSAGES - 1; i++) s->history[i] = s->history[i + 1];
        strncpy(s->history[MAX_MESSAGES - 1].text, text, MSG_SIZE - 1);
        s->history[MAX_MESSAGES - 1].color = color;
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
        if (origin && saveptr) {
            char display[MSG_SIZE];
            snprintf(display, sizeof(display), "[%s]: %s", origin, saveptr);
            
            // Si el origen es distinto al servidor o broadcast, es un mensaje directo
            // Para simplificar, asumimos que si no es un comando del sistema, 
            // intentamos ver si es para una sesion privada.
            // Nota: El protocolo no distingue explicitamente entre Broadcast y Directo al RECIBIR,
            // ambos llegan como MSG|origen|mensaje. 
            // Usaremos la convencion de que si conocemos al usuario, va a su tab.
            // Si no, podemos preguntar o mandarlo a General. 
            // MEJORA: Enviar todos los MSG a General Y a su Tab si existe.
            
            int sid = FindSession(origin);
            if (sid == -1 && strcmp(origin, "Servidor") != 0) {
                // Crear nueva pestaña si no existe
                sid = CreateSession(origin);
            }
            
            if (sid != -1) AddChatMessage(sid, display, RAYWHITE);
            AddChatMessage(0, display, RAYWHITE); // Tambien a General para no perder hilo
        }
    } else if (strcmp(type, "OK") == 0) {
        strtok_r(NULL, "|", &saveptr); 
        if (saveptr) AddChatMessage(g_current_session, saveptr, SKYBLUE);
    } else if (strcmp(type, "ERROR") == 0) {
        char *code_str = strtok_r(NULL, "|", &saveptr);
        int code = code_str ? atoi(code_str) : 0;
        Color err_color = (code >= 500) ? RED : ORANGE;
        if (saveptr) AddChatMessage(g_current_session, saveptr, err_color);
    } else if (strcmp(type, "LIST_RESP") == 0) {
        AddChatMessage(0, "--- Usuarios Conectados ---", GOLD);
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
            AddChatMessage(0, display, GOLD);
            user_info = strtok_r(NULL, "|", &saveptr);
        }
    } else if (strcmp(type, "WHOIS_RESP") == 0) {
        char *user = strtok_r(NULL, "|", &saveptr);
        char *ip = strtok_r(NULL, "|", &saveptr);
        char *status = strtok_r(NULL, "|", &saveptr);
        if (user && ip && status) {
            char display[MSG_SIZE];
            snprintf(display, sizeof(display), "[INFO] %s | IP: %s | Status: %s", user, ip, status);
            AddChatMessage(g_current_session, display, GREEN);
        }
    }
}

static void *gui_receiver_thread(void *arg) {
    char buf[BUFFER_SIZE];
    int buf_len = 0;
    while (g_running) {
        int bytes = recv(g_socket, buf + buf_len, BUFFER_SIZE - buf_len - 1, 0);
        if (bytes <= 0) {
            AddChatMessage(0, "[SISTEMA]: Conexion perdida con el servidor", RED);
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

    // Inicializar sesiones
    memset(g_sessions, 0, sizeof(g_sessions));
    CreateSession("GENERAL");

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
                // Comandos globales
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
                        
                        int sid = CreateSession(rest);
                        if (sid != -1) {
                            char local_msg[MSG_SIZE];
                            snprintf(local_msg, sizeof(local_msg), "[Yo -> %s]: %s", rest, space + 1);
                            AddChatMessage(sid, local_msg, LIGHTGRAY);
                        }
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
                // Envío contextual según pestaña
                if (g_current_session == 0) {
                    // Estamos en GENERAL -> Broadcast
                    snprintf(packet, sizeof(packet), "BROADCAST|%s|%s\n", g_username, g_input_buffer);
                    net_send(packet);
                    char local_msg[MSG_SIZE];
                    snprintf(local_msg, sizeof(local_msg), "[Yo]: %s", g_input_buffer);
                    AddChatMessage(0, local_msg, LIGHTGRAY);
                } else {
                    // Estamos en una pestaña privada -> Direct
                    snprintf(packet, sizeof(packet), "DIRECT|%s|%s|%s\n", g_username, g_sessions[g_current_session].name, g_input_buffer);
                    net_send(packet);
                    char local_msg[MSG_SIZE];
                    snprintf(local_msg, sizeof(local_msg), "[Yo]: %s", g_input_buffer);
                    AddChatMessage(g_current_session, local_msg, LIGHTGRAY);
                }
            }
            memset(g_input_buffer, 0, INPUT_SIZE);
            g_input_len = 0;
        }

        BeginDrawing();
            ClearBackground(DARKGRAY);
            
            // Dibujar pestañas
            float tab_x = 20;
            for (int i = 0; i < MAX_SESSIONS; i++) {
                if (!g_sessions[i].active) continue;

                float text_w = MeasureText(g_sessions[i].name, 15);
                Rectangle tab_rect = { tab_x, 5, text_w + 20, 25 };
                
                // Detectar click en pestaña
                if (CheckCollisionPointRec(GetMousePosition(), tab_rect)) {
                    if (IsMouseButtonPressed(MOUSE_LEFT_BUTTON)) {
                        g_current_session = i;
                        g_sessions[i].has_unread = false;
                    }
                }

                Color tab_color = (i == g_current_session) ? LIGHTGRAY : GRAY;
                DrawRectangleRec(tab_rect, tab_color);
                DrawRectangleLinesEx(tab_rect, 1, BLACK);
                
                Color text_color = BLACK;
                if (g_sessions[i].has_unread && i != g_current_session) text_color = RED;
                
                DrawText(g_sessions[i].name, tab_x + 10, 10, 15, text_color);
                tab_x += text_w + 25;
            }

            // Barra de comandos rápidos (Mejorada para legibilidad)
            DrawRectangle(20, 35, SCREEN_WIDTH - 40, 25, (Color){ 30, 30, 30, 255 }); // Negro suave
            DrawRectangleLines(20, 35, SCREEN_WIDTH - 40, 25, DARKBLUE);            // Borde azul
            
            DrawText("COMANDOS:", 30, 40, 16, GOLD);
            DrawText("/list", 125, 40, 16, RAYWHITE);
            DrawText("/whois <user>", 180, 40, 16, RAYWHITE);
            DrawText("/status <tipo>", 305, 40, 16, RAYWHITE);
            DrawText("/exit", 425, 40, 16, RAYWHITE);
            DrawText("|  GENERAL: Broadcast  |  PRIVADO: Mensaje Directo", 485, 40, 16, SKYBLUE);

            // Area de chat (ajustada para dar espacio a la barra)
            DrawRectangle(20, 65, SCREEN_WIDTH - 40, SCREEN_HEIGHT - 145, BLACK);
            DrawRectangleLines(20, 65, SCREEN_WIDTH - 40, SCREEN_HEIGHT - 145, LIGHTGRAY);

            pthread_mutex_lock(&g_chat_mutex);
            ChatSession *curr = &g_sessions[g_current_session];
            for (int i = 0; i < curr->msg_count; i++) {
                DrawText(curr->history[i].text, 40, 75 + (i * 25), 20, curr->history[i].color);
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
