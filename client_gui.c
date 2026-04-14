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
