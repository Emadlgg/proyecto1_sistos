#define _DEFAULT_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <unistd.h>
#include "raylib.h"

#include <math.h>

#define SCREEN_WIDTH  900
#define SCREEN_HEIGHT 600
#define MAX_MESSAGES  18
#define MSG_SIZE      256
#define INPUT_SIZE    128
#define BUFFER_SIZE   1024
#define PACKET_SIZE   (INPUT_SIZE + 128)

#define MAX_SESSIONS  10

// Paleta de colores Cyber (TRON/MATRIX vibe)
#define C_BG      (Color){ 5, 5, 12, 255 }      // Negro-Azulado muy profundo
#define C_CYAN    (Color){ 0, 255, 255, 255 }   // Cian Tron
#define C_GREEN   (Color){ 0, 255, 65, 255 }    // Verde Matrix
#define C_ORANGE  (Color){ 255, 140, 0, 255 }   // Naranja Neón
#define C_GRID    (Color){ 0, 255, 255, 20 }    // Rejilla azul muy tenue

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

static Sound g_snd_msg;
static Sound g_snd_sys;

// Generar un sonido de "blip" digital proceduramente (C pura)
Sound GenCyberBeep(float freq, float duration) {
    Wave wave = { 0 };
    wave.frameCount = (int)(44100 * duration);
    wave.sampleRate = 44100;
    wave.sampleSize = 16;
    wave.channels = 1;
    wave.data = malloc(wave.frameCount * sizeof(short));
    short *samples = (short *)wave.data;
    for (int i = 0; i < wave.frameCount; i++) {
        float t = (float)i / 44100.0f;
        // Onda cuadrada suavizada para vibra digital
        float val = sinf(2.0f * PI * freq * t) > 0 ? 0.8f : -0.8f;
        // Envolvente de decaimiento lineal
        float env = 1.0f - ((float)i / (float)wave.frameCount);
        samples[i] = (short)(val * 3000.0f * env);
    }
    Sound snd = LoadSoundFromWave(wave);
    free(wave.data); 
    return snd;
}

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
    
    if (session_idx != g_current_session) {
        s->has_unread = true;
        PlaySound(g_snd_msg);
    }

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

    InitWindow(SCREEN_WIDTH, SCREEN_HEIGHT, "PROTOTIPO - PROTOCOLO_SEGURIDAD_V1");
    
    // Inicializar audio de forma segura
    InitAudioDevice();
    bool audio_ready = IsAudioDeviceReady();
    if (!audio_ready) {
        fprintf(stderr, "[AVISO] No se detectó dispositivo de audio. Iniciando en modo silencioso.\n");
    }

    // Solo generar sonidos si el dispositivo está listo
    if (audio_ready) {
        g_snd_msg = GenCyberBeep(880.0f, 0.1f);
        g_snd_sys = GenCyberBeep(440.0f, 0.05f);
    }

    while (!WindowShouldClose() && g_running) {
        int key = GetCharPressed();
        while (key > 0) {
            if ((key >= 32) && (key <= 125) && (g_input_len < INPUT_SIZE - 1)) {
                g_input_buffer[g_input_len++] = (char)key;
                g_input_buffer[g_input_len] = '\0';
                if (audio_ready) PlaySound(g_snd_sys);
            }
            key = GetCharPressed();
        }
        if (IsKeyPressed(KEY_BACKSPACE) && g_input_len > 0) g_input_buffer[--g_input_len] = '\0';

        if (IsKeyPressed(KEY_ENTER) && g_input_len > 0) {
            char packet[PACKET_SIZE];
            sanitize_input(g_input_buffer);
            if (audio_ready) PlaySound(g_snd_sys);

            if (g_input_buffer[0] == '/') {
                // ... (resto del código de comandos igual)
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
                            snprintf(local_msg, sizeof(local_msg), ">> [OUTGOING]: %s", space + 1);
                            AddChatMessage(sid, local_msg, C_CYAN);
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
                // Envío contextual
                if (g_current_session == 0) {
                    snprintf(packet, sizeof(packet), "BROADCAST|%s|%s\n", g_username, g_input_buffer);
                    net_send(packet);
                    char local_msg[MSG_SIZE];
                    snprintf(local_msg, sizeof(local_msg), ">> [GLOBAL]: %s", g_input_buffer);
                    AddChatMessage(0, local_msg, GRAY);
                } else {
                    snprintf(packet, sizeof(packet), "DIRECT|%s|%s|%s\n", g_username, g_sessions[g_current_session].name, g_input_buffer);
                    net_send(packet);
                    char local_msg[MSG_SIZE];
                    snprintf(local_msg, sizeof(local_msg), ">> [DIRECT]: %s", g_input_buffer);
                    AddChatMessage(g_current_session, local_msg, GRAY);
                }
            }
            memset(g_input_buffer, 0, INPUT_SIZE);
            g_input_len = 0;
        }

        BeginDrawing();
            // ... (resto del código de dibujo igual)
            ClearBackground(C_BG);
            
            // 1. Dibujar Rejilla sutil (The Grid)
            for (int i = 0; i < SCREEN_WIDTH; i += 40) DrawLine(i, 0, i, SCREEN_HEIGHT, C_GRID);
            for (int i = 0; i < SCREEN_HEIGHT; i += 40) DrawLine(0, i, SCREEN_WIDTH, i, C_GRID);

            // 2. Dibujar pestañas Estilo Terminal
            float tab_x = 20;
            for (int i = 0; i < MAX_SESSIONS; i++) {
                if (!g_sessions[i].active) continue;

                char tab_text[128];
                snprintf(tab_text, sizeof(tab_text), "[ %s ]", g_sessions[i].name);
                float text_w = MeasureText(tab_text, 16);
                Rectangle tab_rect = { tab_x, 5, text_w + 10, 25 };
                
                if (CheckCollisionPointRec(GetMousePosition(), tab_rect)) {
                    if (IsMouseButtonPressed(MOUSE_LEFT_BUTTON)) {
                        g_current_session = i;
                        g_sessions[i].has_unread = false;
                        if (audio_ready) PlaySound(g_snd_sys);
                    }
                }

                if (i == g_current_session) {
                    DrawRectangleRec(tab_rect, (Color){ 0, 255, 255, 40 });
                    DrawRectangleLinesEx(tab_rect, 1, C_CYAN);
                }
                
                Color text_color = (i == g_current_session) ? C_CYAN : GRAY;
                if (g_sessions[i].has_unread && i != g_current_session) text_color = C_ORANGE;
                
                DrawText(tab_text, tab_x + 5, 10, 16, text_color);
                tab_x += text_w + 15;
            }

            // 3. Barra de comandos (Cyber Style)
            DrawRectangle(20, 35, SCREEN_WIDTH - 40, 25, (Color){ 0, 0, 0, 200 });
            DrawRectangleLinesEx((Rectangle){ 20, 35, SCREEN_WIDTH - 40, 25 }, 1, C_CYAN);
            
            DrawText(">_ COMMANDS:", 30, 40, 16, C_GREEN);
            DrawText("/list", 135, 40, 16, RAYWHITE);
            DrawText("/whois", 190, 40, 16, RAYWHITE);
            DrawText("/status", 255, 40, 16, RAYWHITE);
            DrawText("/exit", 325, 40, 16, RAYWHITE);
            DrawText("|  ACTIVE_NODE: BROADCAST", 400, 40, 16, C_CYAN);

            // 4. Area de chat
            DrawRectangle(20, 65, SCREEN_WIDTH - 40, SCREEN_HEIGHT - 145, (Color){ 0, 0, 0, 180 });
            DrawRectangleLinesEx((Rectangle){ 20, 65, SCREEN_WIDTH - 40, SCREEN_HEIGHT - 145 }, 2, C_CYAN);

            pthread_mutex_lock(&g_chat_mutex);
            ChatSession *curr = &g_sessions[g_current_session];
            for (int i = 0; i < curr->msg_count; i++) {
                DrawText(curr->history[i].text, 40, 75 + (i * 25), 20, curr->history[i].color);
            }
            pthread_mutex_unlock(&g_chat_mutex);

            // 5. Input Field
            DrawRectangle(20, SCREEN_HEIGHT - 60, SCREEN_WIDTH - 40, 40, (Color){ 0, 30, 30, 255 });
            DrawRectangleLinesEx((Rectangle){ 20, SCREEN_HEIGHT - 60, SCREEN_WIDTH - 40, 40 }, 1, C_CYAN);
            DrawText("SYSTEM@CORE:~$ ", 30, SCREEN_HEIGHT - 50, 20, C_GREEN);
            DrawText(g_input_buffer, 30 + MeasureText("SYSTEM@CORE:~$ ", 20), SCREEN_HEIGHT - 50, 20, RAYWHITE);
            
            if (((int)(GetTime() * 2) % 2) == 0) {
                float cur_x = 30 + MeasureText("SYSTEM@CORE:~$ ", 20) + MeasureText(g_input_buffer, 20);
                DrawRectangle(cur_x, SCREEN_HEIGHT - 50, 12, 20, C_GREEN);
            }

            // 6. Efecto de Scanlines (CRT vibe)
            for (int i = 0; i < SCREEN_HEIGHT; i += 4) {
                DrawLine(0, i, SCREEN_WIDTH, i, (Color){ 0, 0, 0, 25 });
            }

        EndDrawing();
    }

    CloseWindow();
    if (audio_ready) {
        UnloadSound(g_snd_msg);
        UnloadSound(g_snd_sys);
    }
    CloseAudioDevice();
    if (g_socket != -1) close(g_socket);
    return 0;
}
