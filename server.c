/*
Project: Fighting Game - Cliente/Servidor em C (SDL2)
Arquitetura: servidor autoritativo (aceita 2 clientes), clientes SDL2 que enviam inputs e desenham estado.
Requisitos: Linux, gcc, pthreads, libsdl2-dev

Arquivos incluídos neste documento:
 - server.c   : servidor autoritativo
 - client.c   : cliente SDL2 (render + inputs)
 - Makefile
 - README.md

Compilar:
 make

Executar:
 1) ./server
 2) ./client 127.0.0.1    (janela do jogador 1)
 3) ./client 127.0.0.1    (janela do jogador 2)

Controles (cliente):
 - A / D  => mover esquerda/direita
 - W     => pular (jump)
 - J     => soco (punch)
 - K     => chute (kick)
 - S     => block

Notas:
 - Implementação didática: protocolo binário simples, servidor roda tick a 60Hz.
 - Este código é um ponto de partida. Produção exigiria tratamento de erros, segurança e otimizações.
*/

// ========================= server.c =========================

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <arpa/inet.h>
#include <pthread.h>
#include <time.h>
#include <stdint.h>

#define PORT 5001
#define MAX_CLIENTS 2
#define TICK_HZ 60
#define TICK_USEC (1000000 / TICK_HZ)
#define WORLD_WIDTH 800
#define WORLD_HEIGHT 400

// Input bits
#define BTN_LEFT  (1<<0)
#define BTN_RIGHT (1<<1)
#define BTN_JUMP  (1<<2)
#define BTN_PUNCH (1<<3)
#define BTN_KICK  (1<<4)
#define BTN_BLOCK (1<<5)

#pragma pack(push,1)
typedef struct {
    uint8_t player_id; // 1 or 2
    uint8_t seq;       // simple sequence
    uint8_t buttons;   // bit flags
    int8_t  pad;
} InputPacket;

typedef struct {
    uint32_t tick;      // server tick
    int16_t p1_x, p1_y; int16_t p1_hp; uint8_t p1_state; // state enum
    int16_t p2_x, p2_y; int16_t p2_hp; uint8_t p2_state;
} GameStatePacket;
#pragma pack(pop)

// Player runtime state
typedef struct {
    int sock;
    int connected;
    int id; // 1 or 2
    uint8_t last_seq;
    uint8_t buttons;
} ClientInfo;

ClientInfo clients[MAX_CLIENTS];
pthread_mutex_t clients_mutex = PTHREAD_MUTEX_INITIALIZER;

// authoritative game state
int p1_x = 100, p1_y = 300, p1_hp = 100; uint8_t p1_state = 0;
int p2_x = 700, p2_y = 300, p2_hp = 100; uint8_t p2_state = 0;

int running = 1;

void send_game_state_to_all(uint32_t tick) {
    GameStatePacket gs;
    memset(&gs,0,sizeof(gs));
    gs.tick = htonl(tick);
    gs.p1_x = htons((int16_t)p1_x);
    gs.p1_y = htons((int16_t)p1_y);
    gs.p1_hp = htons((int16_t)p1_hp);
    gs.p1_state = p1_state;
    gs.p2_x = htons((int16_t)p2_x);
    gs.p2_y = htons((int16_t)p2_y);
    gs.p2_hp = htons((int16_t)p2_hp);
    gs.p2_state = p2_state;

    pthread_mutex_lock(&clients_mutex);
    for (int i=0;i<MAX_CLIENTS;i++) {
        if (clients[i].connected) {
            ssize_t s = send(clients[i].sock, &gs, sizeof(gs), MSG_NOSIGNAL);
            (void)s;
        }
    }
    pthread_mutex_unlock(&clients_mutex);
}

void clamp_positions() {
    if (p1_x < 0) p1_x = 0; if (p1_x > WORLD_WIDTH) p1_x = WORLD_WIDTH;
    if (p2_x < 0) p2_x = 0; if (p2_x > WORLD_WIDTH) p2_x = WORLD_WIDTH;
}

void process_inputs_and_update() {
    // Very simple processing: for each client, read the latest buttons stored and apply movement/attacks
    pthread_mutex_lock(&clients_mutex);
    uint8_t b1 = clients[0].connected ? clients[0].buttons : 0;
    uint8_t b2 = clients[1].connected ? clients[1].buttons : 0;
    pthread_mutex_unlock(&clients_mutex);

    // p1 movement
    if (b1 & BTN_LEFT) p1_x -= 6;
    if (b1 & BTN_RIGHT) p1_x += 6;
    // p2 movement
    if (b2 & BTN_LEFT) p2_x -= 6;
    if (b2 & BTN_RIGHT) p2_x += 6;

    // attacks: check range and apply damage
    int dist = abs(p1_x - p2_x);
    if ((b1 & BTN_PUNCH) && dist < 80 && !(b2 & BTN_BLOCK)) {
        // p1 hits p2
        p2_hp -= 6;
        p1_state = 1; // punching
    } else if (b1 & BTN_PUNCH) p1_state = 1; else p1_state = 0;

    if ((b2 & BTN_PUNCH) && dist < 80 && !(b1 & BTN_BLOCK)) {
        p1_hp -= 6;
        p2_state = 1;
    } else if (b2 & BTN_PUNCH) p2_state = 1; else p2_state = 0;

    // kicks stronger but shorter range
    if ((b1 & BTN_KICK) && dist < 60 && !(b2 & BTN_BLOCK)) { p2_hp -= 9; p1_state = 2; } else if (b1 & BTN_KICK) p1_state = 2;
    if ((b2 & BTN_KICK) && dist < 60 && !(b1 & BTN_BLOCK)) { p1_hp -= 9; p2_state = 2; } else if (b2 & BTN_KICK) p2_state = 2;

    // clamp HP
    if (p1_hp < 0) p1_hp = 0; if (p1_hp > 100) p1_hp = 100;
    if (p2_hp < 0) p2_hp = 0; if (p2_hp > 100) p2_hp = 100;

    clamp_positions();
}

void *client_recv_thread(void *arg) {
    ClientInfo *ci = (ClientInfo*)arg;
    InputPacket ip;
    while (ci->connected) {
        ssize_t n = recv(ci->sock, &ip, sizeof(ip), 0);
        if (n <= 0) { // disconnect
            perror("recv client");
            ci->connected = 0; close(ci->sock); break;
        }
        // store latest buttons
        pthread_mutex_lock(&clients_mutex);
        ci->buttons = ip.buttons;
        ci->last_seq = ip.seq;
        pthread_mutex_unlock(&clients_mutex);
    }
    return NULL;
}

int find_free_client_slot() {
    for (int i=0;i<MAX_CLIENTS;i++) if (!clients[i].connected) return i;
    return -1;
}

int main(int argc, char **argv) {
    int listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd < 0) { perror("socket"); return 1; }
    int opt = 1; setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr; memset(&addr,0,sizeof(addr));
    addr.sin_family = AF_INET; addr.sin_port = htons(PORT); addr.sin_addr.s_addr = INADDR_ANY;
    if (bind(listen_fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) { perror("bind"); return 1; }
    if (listen(listen_fd, 4) < 0) { perror("listen"); return 1; }

    printf("Servidor de luta iniciado na porta %d\n", PORT);

    for (int i=0;i<MAX_CLIENTS;i++) { clients[i].connected = 0; clients[i].sock = -1; clients[i].id = i+1; clients[i].buttons = 0; }

    // thread to accept connections
    pthread_t accept_thread;
    pthread_create(&accept_thread, NULL, (void*(*)(void*))({
        void *_accept_loop(void *_) {
            while (running) {
                int client_sock = accept(listen_fd, NULL, NULL);
                if (client_sock < 0) continue;
                int slot = find_free_client_slot();
                if (slot < 0) { close(client_sock); continue; }
                clients[slot].sock = client_sock; clients[slot].connected = 1; clients[slot].buttons = 0;
                printf("Cliente conectado no slot %d (fd=%d)\n", slot, client_sock);
                // send initial handshake msg: which player id
                uint8_t idmsg = (uint8_t)(slot+1);
                send(client_sock, &idmsg, 1, MSG_NOSIGNAL);
                // spawn recv thread
                pthread_t tid; pthread_create(&tid, NULL, client_recv_thread, &clients[slot]); pthread_detach(tid);
            }
            return NULL;
        }
        _accept_loop;
    }) , NULL);

    // main server game loop
    uint32_t tick = 0;
    struct timespec ts;
    while (running) {
        // tick
        process_inputs_and_update();
        send_game_state_to_all(tick);
        tick++;
        usleep(TICK_USEC);
    }

    close(listen_fd);
    return 0;
}


