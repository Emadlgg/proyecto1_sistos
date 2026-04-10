# Chat Multithread

Sistema de chat en C con arquitectura cliente-servidor, desarrollado para el curso CC3064 Sistemas Operativos — Universidad del Valle de Guatemala, Ciclo 1 2026.

## Descripción

El sistema permite la comunicación en tiempo real entre múltiples usuarios conectados a una red local. Un proceso actúa como servidor central que gestiona las conexiones y enruta los mensajes, mientras que cada usuario corre un proceso cliente independiente. Tanto el servidor como el cliente utilizan multithreading para manejar operaciones concurrentes.

## Estructura del proyecto

```
chat-multithread/
├── server.c          # Servidor: manejo de conexiones, hilos y enrutamiento
├── client.c          # Cliente: hilo emisor y hilo receptor
├── README.md
└── docs/
    └── protocolo.pdf # Definición del protocolo de comunicación
```

## Requisitos

- Sistema operativo Linux
- GCC
- POSIX Threads (pthreads)

## Compilación

```bash
gcc -Wall -o server server.c -lpthread
gcc -Wall -o client client.c -lpthread
```

## Uso

**Iniciar el servidor:**
```bash
./server <puerto>
```
Al arrancar, el servidor imprime su IP y puerto en la terminal. Compartir esa IP con los demás usuarios para que puedan conectarse.

**Conectar un cliente:**
```bash
./client <usuario> <IP_servidor> <puerto>
```

**Ejemplo:**
```bash
# En la máquina del servidor
./server 8080

# En cada máquina cliente
./client osman 192.168.1.10 8080
```

## Comandos disponibles en el cliente

| Comando | Descripción |
|---|---|
| `BROADCAST <mensaje>` | Envía un mensaje a todos los usuarios conectados |
| `DIRECT <usuario> <mensaje>` | Envía un mensaje privado a un usuario específico |
| `LIST` | Muestra los usuarios conectados y su status |
| `WHOIS <usuario>` | Muestra la IP y status de un usuario |
| `STATUS <ACTIVO\|OCUPADO\|INACTIVO>` | Cambia tu status |
| `HELP` | Muestra los comandos disponibles |
| `EXIT` | Desconecta al usuario y cierra el cliente |

## Protocolo

Los mensajes entre cliente y servidor siguen el formato:

```
TIPO|param1|param2|...\n
```

Las respuestas del servidor incluyen un código numérico y un mensaje descriptivo:

```
OK|200|Operación exitosa
ERROR|404|Usuario no encontrado
```

La definición completa del protocolo se encuentra en `docs/protocolo.pdf`.

## Integrantes

- [Nombre 1]
- [Nombre 2]
- [Nombre 3]
