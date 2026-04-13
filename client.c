/*
 * client.c — Cliente de chat multithread
 * CC3064 Sistemas Operativos — Universidad del Valle de Guatemala, Ciclo 1 2026
 *
 * Arquitectura:
 *   - Hilo Principal (Escritor): lee stdin con fgets, traduce comandos /slash
 *     al protocolo TIPO|param1|param2\n y los envía con send().
 *   - Hilo Receptor (Lector): hace recv() en loop, parsea respuestas del
 *     servidor con strtok_r y las imprime con formato limpio.
 *
 * Uso:
 *   ./client <nombredeusuario> <IPdelservidor> <puertodelservidor>
 *
 * Compilación:
 *   gcc -Wall -o client client.c -lpthread
 */

/* =========================================================================
 * INCLUDES
 * ========================================================================= */
#include <arpa/inet.h>  /* inet_pton, INET_ADDRSTRLEN                   */
#include <netinet/in.h> /* sockaddr_in                                   */
#include <pthread.h>    /* POSIX Threads (req. 2)                        */
#include <signal.h>     /* SIGPIPE — compatibilidad macOS (req. 2)      */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h> /* socket, send, recv, setsockopt               */
#include <unistd.h>

/* =========================================================================
 * CONSTANTES
 * ========================================================================= */
#define BUFFER_SIZE 1024
#define USERNAME_SIZE 64
#define INPUT_SIZE 1024
#define PACKET_SIZE (INPUT_SIZE + USERNAME_SIZE + 128)

/* Sanitiza el input del usuario reemplazando '|' para no romper el protocolo */
static void sanitize_input(char *s) {
  for (; *s; s++) {
    if (*s == '|') *s = ' ';
  }
}

/* =========================================================================
 * ESTADO GLOBAL COMPARTIDO ENTRE HILOS
 *
 * Rúbrica req. 2: los dos hilos comparten el socket y el nombre de usuario.
 * 'running' actúa como bandera de terminación atómica (volatile).
 * ========================================================================= */
static int g_socket = -1;              /* fd del socket TCP       */
static char g_username[USERNAME_SIZE]; /* nombre de usuario local */
static volatile int g_running = 1;     /* 0 = salir de los loops  */

/* =========================================================================
 * FUNCIÓN AUXILIAR: imprimir el prompt local
 *
 * Rúbrica req. 4-3: el prompt siempre se muestra como "[usuario]: ".
 * Se utiliza desde AMBOS hilos (receptor para re-pintarlo, escritor para
 * la primera impresión).
 * ========================================================================= */
static void print_prompt(void) {
  printf("[%s]: ", g_username);
  fflush(stdout);
}

/* =========================================================================
 * FUNCIÓN AUXILIAR: enviar una cadena por el socket
 * ========================================================================= */
static void net_send(const char *msg) {
  if (send(g_socket, msg, strlen(msg), 0) < 0) {
    perror("[ERROR] send");
  }
}

/* =========================================================================
 * HILO RECEPTOR (LECTOR)
 *
 * Rúbrica req. 2: hilo dedicado exclusivamente a recv() en loop infinito.
 * Rúbrica req. 5: parsea mensajes del servidor con strtok_r (seguro para
 *                 multihilo) y los imprime formateados.
 * Rúbrica req. 4: antes de imprimir, borra la línea actual con \r\033[K
 *                 y luego vuelve a dibujar el prompt.
 * ========================================================================= */
static void process_server_message(char *msg) {
  char tmp[BUFFER_SIZE];
  strncpy(tmp, msg, BUFFER_SIZE - 1);
  char *saveptr = NULL;
  char *type = strtok_r(tmp, "|", &saveptr);

  if (!type) return;

  /* ------- Req. 4-1: borrar lo que el usuario estaba escribiendo -- */
  printf("\r\033[K");

    /* ------- Req. 5: formatear según el tipo de respuesta ----------- */

    if (strcmp(type, "MSG") == 0) {
      /*
       * Protocolo recibido: MSG|<origen>|<mensaje>
       * Req. 5: imprimir "Mensaje de <origen>: <mensaje>"
       */
      char *origin = strtok_r(NULL, "|", &saveptr);
      char *message = strtok_r(NULL, "", &saveptr); /* resto de la línea */
      if (origin && message) {
        printf("Mensaje de %s: %s\n", origin, message);
      }

    } else if (strcmp(type, "LIST_RESP") == 0) {
      /*
       * Protocolo recibido: LIST_RESP|usr1:status|usr2:status|...
       * Req. 5: imprimir una lista formateada, un usuario por línea.
       */
      printf("--- Usuarios conectados ---\n");
      char *entry;
      while ((entry = strtok_r(NULL, "|", &saveptr)) != NULL) {
        /* Cada entry tiene el formato "usuario:STATUS" */
        char *colon = strchr(entry, ':');
        if (colon) {
          *colon = '\0'; /* separar usuario y status */
          printf("  %-20s  [%s]\n", entry, colon + 1);
        } else {
          printf("  %s\n", entry);
        }
      }
      printf("---------------------------\n");

    } else if (strcmp(type, "WHOIS_RESP") == 0) {
      /*
       * Protocolo recibido: WHOIS_RESP|<usuario>|<ip>|<status>
       * Req. 5: imprimir información clara.
       */
      char *usr = strtok_r(NULL, "|", &saveptr);
      char *ip = strtok_r(NULL, "|", &saveptr);
      char *status = strtok_r(NULL, "|", &saveptr);
      if (usr && ip && status) {
        printf("--- WHOIS: %s ---\n", usr);
        printf("  IP:     %s\n", ip);
        printf("  Status: %s\n", status);
        printf("------------------\n");
      }

    } else if (strcmp(type, "OK") == 0) {
      /*
       * Protocolo recibido: OK|<codigo>|<descripcion>
       * Req. 5: alerta de sistema positiva.
       */
      char *code = strtok_r(NULL, "|", &saveptr);
      char *desc = strtok_r(NULL, "|", &saveptr);
      if (code && desc) {
        printf("[SISTEMA]: %s (%s)\n", desc, code);
      } else {
        printf("[SISTEMA]: OK\n");
      }

    } else if (strcmp(type, "ERROR") == 0) {
      /*
       * Protocolo recibido: ERROR|<codigo>|<descripcion>
       * Req. 5: alerta de sistema de error.
       */
      char *code = strtok_r(NULL, "|", &saveptr);
      char *desc = strtok_r(NULL, "|", &saveptr);
      if (code && desc) {
        printf("[ERROR %s]: %s\n", code, desc);
      } else {
        printf("[ERROR]: desconocido\n");
      }

    } else {
      /* Tipo de mensaje no reconocido — mostrar en crudo */
      printf("[SISTEMA]: %s\n", buf);
    }

    /* ------- Req. 4-3: re-dibujar el prompt después de imprimir ---- */
    print_prompt();
  }

static void *receiver_thread(void *arg) {
  (void)arg;

  char buf[BUFFER_SIZE];
  int buf_len = 0;

  while (g_running) {
    int bytes = recv(g_socket, buf + buf_len, BUFFER_SIZE - buf_len - 1, 0);

    if (bytes <= 0) {
      if (g_running) {
        printf("\r\033[K");
        printf("[SISTEMA]: Conexion con el servidor perdida.\n");
        fflush(stdout);
        g_running = 0;
      }
      break;
    }

    buf_len += bytes;
    buf[buf_len] = '\0';

    char *line_start = buf;
    char *newline;
    while ((newline = strchr(line_start, '\n')) != NULL) {
      *newline = '\0';
      if (strlen(line_start) > 0) {
        process_server_message(line_start);
      }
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

/* =========================================================================
 * AYUDA LOCAL (comando /help)
 *
 * Rúbrica req. 3: /help no envía nada, imprime instrucciones locales.
 * ========================================================================= */
static void print_help(void) {
  printf("\n=== Comandos disponibles ===\n");
  printf("  /all <mensaje>              — Broadcast a todos los usuarios\n");
  printf("  /msg <destino> <mensaje>    — Mensaje privado a un usuario\n");
  printf("  /status <ACTIVO|OCUPADO|INACTIVO> — Cambiar tu status\n");
  printf("  /list                       — Ver usuarios conectados\n");
  printf("  /whois <usuario>            — Ver IP y status de un usuario\n");
  printf("  /help                       — Mostrar esta ayuda\n");
  printf("  /exit                       — Desconectarse y salir\n");
  printf("============================\n\n");
}

/* =========================================================================
 * HILO PRINCIPAL — ESCRITOR (loop de lectura de stdin)
 *
 * Rúbrica req. 2: hilo principal dedicado a leer stdin con fgets y enviar.
 * Rúbrica req. 3: traduce comandos /slash al protocolo TIPO|params\n.
 * ========================================================================= */
static void writer_loop(void) {
  char input[INPUT_SIZE];
  char packet[PACKET_SIZE];

  /* Imprimir prompt inicial */
  print_prompt();

  while (g_running) {

    /* --- Req. 2: leer input del usuario desde stdin con fgets --- */
    if (!fgets(input, sizeof(input), stdin)) {
      /* EOF (Ctrl+D) — tratar como /exit */
      break;
    }

    /* Eliminar el '\n' que deja fgets */
    input[strcspn(input, "\n")] = '\0';

    /* Ignorar líneas vacías */
    if (strlen(input) == 0) {
      print_prompt();
      continue;
    }

    /* -----------------------------------------------------------------
     * Req. 3: rechazar cualquier input que no empiece con '/'
     * ----------------------------------------------------------------- */
    if (input[0] != '/') {
      printf("[LOCAL]: Usa /help para ver los comandos disponibles.\n");
      print_prompt();
      continue;
    }

    /* -----------------------------------------------------------------
     * Req. 3: parsear el comando y traducirlo al protocolo del servidor
     * ----------------------------------------------------------------- */

    /* /all <mensaje>  →  BROADCAST|<usuario>|<mensaje>\n */
    if (strncmp(input, "/all ", 5) == 0) {
      char *message = input + 5;
      sanitize_input(message);
      snprintf(packet, sizeof(packet), "BROADCAST|%s|%s\n", g_username,
               message);
      net_send(packet);

      /* /msg <destino> <mensaje>  →  DIRECT|<usuario>|<destino>|<mensaje>\n */
    } else if (strncmp(input, "/msg ", 5) == 0) {
      char *rest = input + 5;
      /* Separar destino (primera palabra) del mensaje (resto) */
      char *space = strchr(rest, ' ');
      if (!space) {
        printf("[LOCAL]: Uso: /msg <destino> <mensaje>\n");
        print_prompt();
        continue;
      }
      *space = '\0';
      char *dest = rest;
      char *message = space + 1;
      sanitize_input(message);
      snprintf(packet, sizeof(packet), "DIRECT|%s|%s|%s\n", g_username, dest,
               message);
      net_send(packet);

      /* /status <ACTIVO|OCUPADO|INACTIVO>  →  STATUS|<usuario>|<status>\n */
    } else if (strncmp(input, "/status ", 8) == 0) {
      char *status = input + 8;
      /* Validar que sea uno de los tres valores aceptados */
      if (strcmp(status, "ACTIVO") != 0 && strcmp(status, "OCUPADO") != 0 &&
          strcmp(status, "INACTIVO") != 0) {
        printf("[LOCAL]: Status invalido. Usa ACTIVO, OCUPADO o INACTIVO.\n");
        print_prompt();
        continue;
      }
      snprintf(packet, sizeof(packet), "STATUS|%s|%s\n", g_username, status);
      net_send(packet);

      /* /list  →  LIST\n */
    } else if (strcmp(input, "/list") == 0) {
      net_send("LIST\n");

      /* /whois <usuario>  →  WHOIS|<usuario>\n */
    } else if (strncmp(input, "/whois ", 7) == 0) {
      char *target = input + 7;
      snprintf(packet, sizeof(packet), "WHOIS|%s\n", target);
      net_send(packet);

      /* /help  →  solo local, no envía nada al servidor */
    } else if (strcmp(input, "/help") == 0) {
      print_help();
      print_prompt();
      continue;

      /* /exit  →  DISCONNECT|<usuario>\n  y luego cerrar */
    } else if (strcmp(input, "/exit") == 0) {
      snprintf(packet, sizeof(packet), "DISCONNECT|%s\n", g_username);
      net_send(packet);
      printf("[LOCAL]: Desconectado. Hasta luego.\n");
      g_running = 0;
      break;

    } else {
      /* Req. 3: comando con '/' pero no reconocido */
      printf("[LOCAL]: Comando desconocido. Usa /help para ver los "
             "disponibles.\n");
      print_prompt();
      continue;
    }

    /* Volver a mostrar el prompt tras enviar */
    print_prompt();
  }
}

/* =========================================================================
 * MAIN — SECUENCIA DE INICIO
 *
 * Rúbrica req. 1: validación de argc, conexión TCP, registro síncrono,
 *                 y solo si OK se crea el hilo receptor.
 * ========================================================================= */
int main(int argc, char *argv[]) {

  /* --- Req. 1: validar exactamente 4 argumentos --- */
  if (argc != 4) {
    fprintf(stderr,
            "Uso: %s <nombredeusuario> <IPdelservidor> <puertodelservidor>\n",
            argv[0]);
    return 1;
  }

  const char *username = argv[1];
  const char *server_ip = argv[2];
  int port = atoi(argv[3]);

  /* Validar longitud del nombre de usuario */
  if (strlen(username) == 0 || strlen(username) >= USERNAME_SIZE) {
    fprintf(stderr, "Nombre de usuario invalido (1-%d caracteres).\n",
            USERNAME_SIZE - 1);
    return 1;
  }

  /* Validar puerto */
  if (port <= 0 || port > 65535) {
    fprintf(stderr, "Puerto invalido.\n");
    return 1;
  }

  /* Guardar el nombre de usuario en la variable global */
  strncpy(g_username, username, USERNAME_SIZE - 1);

  /* -----------------------------------------------------------------
   * Req. 2 (compatibilidad macOS): ignorar SIGPIPE para que send()
   * devuelva -1 en lugar de matar el proceso si el servidor cierra la
   * conexión. En macOS no existe MSG_NOSIGNAL, así que usamos signal().
   * ----------------------------------------------------------------- */
  signal(SIGPIPE, SIG_IGN);

  /* --- Req. 1-1: crear socket TCP --- */
  g_socket = socket(AF_INET, SOCK_STREAM, 0);
  if (g_socket < 0) {
    perror("[ERROR] socket");
    return 1;
  }

  /* --- Req. 1-1: conectar al servidor --- */
  struct sockaddr_in server_addr;
  memset(&server_addr, 0, sizeof(server_addr));
  server_addr.sin_family = AF_INET;
  server_addr.sin_port = htons(port);

  if (inet_pton(AF_INET, server_ip, &server_addr.sin_addr) <= 0) {
    fprintf(stderr, "[ERROR] IP invalida: %s\n", server_ip);
    close(g_socket);
    return 1;
  }

  if (connect(g_socket, (struct sockaddr *)&server_addr, sizeof(server_addr)) <
      0) {
    perror("[ERROR] connect");
    close(g_socket);
    return 1;
  }

  printf("[LOCAL]: Conectado al servidor %s:%d\n", server_ip, port);

  /* --- Req. 1-2: enviar REGISTER inmediatamente tras conectar --- */
  char reg_packet[BUFFER_SIZE];
  snprintf(reg_packet, sizeof(reg_packet), "REGISTER|%s\n", g_username);
  if (send(g_socket, reg_packet, strlen(reg_packet), 0) < 0) {
    perror("[ERROR] send(REGISTER)");
    close(g_socket);
    return 1;
  }

  /* --- Req. 1-3: recv() bloqueante esperando respuesta al registro --- */
  char resp[BUFFER_SIZE];
  memset(resp, 0, sizeof(resp));
  int bytes = recv(g_socket, resp, sizeof(resp) - 1, 0);
  if (bytes <= 0) {
    fprintf(stderr, "[ERROR] Sin respuesta del servidor al registrarse.\n");
    close(g_socket);
    return 1;
  }
  resp[strcspn(resp, "\n")] = '\0'; /* quitar \n */

  /* Parsear la respuesta: OK|201|... o ERROR|4xx|... */
  char resp_copy[BUFFER_SIZE];
  strncpy(resp_copy, resp, BUFFER_SIZE - 1);
  char *saveptr = NULL;
  char *res_type = strtok_r(resp_copy, "|", &saveptr);
  char *res_code = strtok_r(NULL, "|", &saveptr);
  char *res_desc = strtok_r(NULL, "|", &saveptr);

  if (res_type && strcmp(res_type, "OK") == 0 && res_code &&
      strcmp(res_code, "201") == 0) {
    /* Req. 1-3: registro exitoso */
    printf("[SISTEMA]: %s — Bienvenido, %s!\n",
           res_desc ? res_desc : "Registro exitoso", g_username);
    printf("[LOCAL]: Escribe /help para ver los comandos disponibles.\n\n");

  } else {
    /* Req. 1-3: cualquier error → imprimir motivo y salir con exit(1) */
    fprintf(stderr, "[ERROR]: Registro fallido — %s\n",
            res_desc ? res_desc : resp);
    close(g_socket);
    exit(1);
  }

  /* --- Req. 1-4: solo si el registro fue exitoso, crear hilo receptor --- */
  pthread_t recv_tid;
  if (pthread_create(&recv_tid, NULL, receiver_thread, NULL) != 0) {
    perror("[ERROR] pthread_create");
    close(g_socket);
    return 1;
  }
  pthread_detach(recv_tid);

  /* --- Req. 2: el hilo principal entra en el loop de lectura de stdin --- */
  writer_loop();

  /* -----------------------------------------------------------------------
   * Limpieza: cerrar el socket forzará al hilo receptor a salir de recv()
   * con bytes <= 0, terminando limpiamente.
   * ----------------------------------------------------------------------- */
  g_running = 0;
  close(g_socket);

  return 0;
}