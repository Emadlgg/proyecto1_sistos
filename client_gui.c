#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <unistd.h>
#include "raylib.h"
-
#define SCREEN_WIDTH  900
#define SCREEN_HEIGHT 600
#define MAX_MESSAGES  50
#define MSG_SIZE      256
#define INPUT_SIZE    128

typedef struct {
    char text[MSG_SIZE];
    Color color;
} ChatMessage;

static int g_socket = -1;
static char g_username[64];
static volatile bool g_running = true;
99v   
static ChatMessage g_history[MAX_MESSAGES];
static int g_msg_count = 0;
static pthread_mutex_t g_chat_mutex = PTHREAD_MUTEX_INITIALIZER;

static char g_input_buffer[INPUT_SIZE] = { 0 };
static int g_input_len = 0;


void AddChatMessage(const char* text, Color color) {
    pthread_mutex_lock(&g_chat_mutex);
    
    if (g_msg_count < MAX_MESSAGES) {
        strncpy(g_history[g_msg_count].text, text, MSG_SIZE - 1);
        g_history[g_msg_count].color = color;
        g_msg_count++;
    } else {
        for (int i = 0; i < MAX_MESSAGES - 1; i++) {
            g_history[i] = g_history[i + 1];
        }
        strncpy(g_history[MAX_MESSAGES - 1].text, text, MSG_SIZE - 1);
        g_history[MAX_MESSAGES - 1].color = color;
    }
    
    pthread_mutex_unlock(&g_chat_mutex);
}


int main(int argc, char *argv[]) {
    if (argc > 1) strncpy(g_username, argv[1], 63);
    else strcpy(g_username, "Anonimo");

    InitWindow(SCREEN_WIDTH, SCREEN_HEIGHT, "Proyecto 01 - Chat Multithread");
    SetTargetFPS(60);

    while (!WindowShouldClose() && g_running) {
        
        int key = GetCharPressed();
        while (key > 0) {
            if ((key >= 32) && (key <= 125) && (g_input_len < INPUT_SIZE - 1)) {
                g_input_buffer[g_input_len] = (char)key;
                g_input_len++;
                g_input_buffer[g_input_len] = '\0';
            }
            key = GetCharPressed();
        }

        if (IsKeyPressed(KEY_BACKSPACE) && g_input_len > 0) {
            g_input_len--;
            g_input_buffer[g_input_len] = '\0';
        }

        if (IsKeyPressed(KEY_ENTER) && g_input_len > 0) {
            char my_msg[MSG_SIZE];
            snprintf(my_msg, sizeof(my_msg), "[Tu]: %s", g_input_buffer);
            AddChatMessage(my_msg, GREEN);
            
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
    return 0;
}
