# Makefile para Proyecto 01 - Chat Multithread (GUI)
# Compatible con: Fedora, Ubuntu (WSL) y MacOS

# Nombre del ejecutable
TARGET = client_gui

# Compilador y banderas base
CC = gcc
CFLAGS = -Wall -std=c99 -Wno-missing-braces

# Detección de Plataforma
UNAME_S := $(shell uname -s)

# --- CONFIGURACIÓN PARA LINUX (Ubuntu, Fedora, WSL) ---
ifeq ($(UNAME_S), Linux)
    # En Linux/WSL, Raylib requiere X11 y OpenGL
    # Fedora: sudo dnf install raylib-devel
    # Ubuntu: sudo apt install libraylib-dev
    LDFLAGS = -lraylib -lGL -lm -lpthread -ldl -lrt -lX11
endif

# --- CONFIGURACIÓN PARA MACOS ---
ifeq ($(UNAME_S), Darwin)
    # En MacOS se usan Frameworks nativos
    # brew install raylib
    LDFLAGS = -lraylib -framework OpenGL -framework Cocoa -framework IOKit -framework CoreVideo
endif

# --- REGLAS DE COMPILACIÓN ---

all: $(TARGET)

$(TARGET): client_gui.c
	@echo "Compilando para $(UNAME_S)..."
	$(CC) $(CFLAGS) client_gui.c -o $(TARGET) $(LDFLAGS)
	@echo "¡Compilación exitosa! Ejecuta ./$(TARGET) <usuario> <IP> <puerto>"

clean:
	rm -f $(TARGET)
	@echo "Limpieza completada."

.PHONY: all clean
