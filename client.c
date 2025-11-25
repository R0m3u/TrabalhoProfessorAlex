// ========================= client.c =========================

/*
Cliente SDL2 que conecta ao servidor, envia inputs e desenha o GameState.
Uso: ./client <server_ip>
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <pthread.h>
#include <SDL2/SDL.h>
#include <stdint.h>

#define PORT 5001

#pragma pack(push,1)
typedef struct {
    uint8_t player_id; // 1 or 2
    uint8_t seq;
    uint8_t buttons;
    int8_t pad;
} InputPacket;

typedef struct {
    uint32_t tick;
    int16_t p1_x, p1_y; int16_t p1_hp; uint8_t p1_state;
    int16_t p2_x, p2_y; int16_t p2_hp; uint8_t p2_state;
} GameStatePacket;
#pragma pack(pop)

// input bit masks (client side follows same definitions)
#define BTN_LEFT  (1<<0)
#define BTN_RIGHT (1<<1)
#define BTN_JUMP  (1<<2)
#define BTN_PUNCH (1<<3)
#define BTN_KICK  (1<<4)
#define BTN_BLOCK (1<<5)

int sockfd = -1;
int local_player_id = 0; // assigned by server

lsGameStatePacket current_state;
pthread_mutex_t state_mutex = PTHREAD_MUTEX_INITIALIZER;

volatile int running = 1;

void *network_recv_thread(void *arg) {
    // first byte is player id assigned by server
    uint8_t idbuf;
    ssize_t n = recv(sockfd, &idbuf, 1, 0);
    if (n <= 0) { fprintf(stderr,"Conexao fechada pelo servidor (handshake)\n"); running = 0; return NULL; }
    local_player_id = idbuf;
    printf("Servidor assignou player id: %d\n", local_player_id);

    while (running) {
        GameStatePacket gs;
        ssize_t r = recv(sockfd, &gs, sizeof(gs), 0);
        if (r <= 0) { perror("recv state"); running = 0; break; }
        // convert network to host
        pthread_mutex_lock(&state_mutex);
        gs.tick = ntohl(gs.tick);
        gs.p1_x = ntohs(gs.p1_x);
        gs.p1_y = ntohs(gs.p1_y);
        gs.p1_hp = ntohs(gs.p1_hp);
        gs.p2_x = ntohs(gs.p2_x);
        gs.p2_y = ntohs(gs.p2_y);
        gs.p2_hp = ntohs(gs.p2_hp);
        current_state = gs;
        pthread_mutex_unlock(&state_mutex);
    }
    return NULL;
}

int send_input(uint8_t buttons, uint8_t seq) {
    if (sockfd < 0) return -1;
    InputPacket ip; ip.player_id = (uint8_t)local_player_id; ip.seq = seq; ip.buttons = buttons; ip.pad = 0;
    ssize_t s = send(sockfd, &ip, sizeof(ip), MSG_NOSIGNAL);
    return (s==sizeof(ip)) ? 0 : -1;
}

int main(int argc, char **argv) {
    if (argc < 2) { printf("Usage: %s <server_ip>\n", argv[0]); return 1; }
    const char *server_ip = argv[1];

    sockfd = socket(AF_INET, SOCK_STREAM, 0);
    if (sockfd < 0) { perror("socket"); return 1; }
    struct sockaddr_in serv; memset(&serv,0,sizeof(serv)); serv.sin_family = AF_INET; serv.sin_port = htons(PORT);
    if (inet_pton(AF_INET, server_ip, &serv.sin_addr) <= 0) { perror("inet_pton"); return 1; }
    if (connect(sockfd, (struct sockaddr*)&serv, sizeof(serv)) < 0) { perror("connect"); return 1; }

    pthread_t netthread; pthread_create(&netthread, NULL, network_recv_thread, NULL);

    if (SDL_Init(SDL_INIT_VIDEO) != 0) { fprintf(stderr, "SDL Init erro: %s\n", SDL_GetError()); return 1; }
    SDL_Window *win = SDL_CreateWindow("Fighting Client", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 800, 450, 0);
    SDL_Renderer *ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED);

    SDL_Event e;
    uint8_t buttons = 0; uint8_t seq = 0;
    uint32_t last_send = SDL_GetTicks();

    while (running) {
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { running = 0; break; }
            if (e.type == SDL_KEYDOWN || e.type == SDL_KEYUP) {
                int down = (e.type == SDL_KEYDOWN);
                SDL_Keycode k = e.key.keysym.sym;
                if (k == SDLK_a) { if (down) buttons |= BTN_LEFT; else buttons &= ~BTN_LEFT; }
                if (k == SDLK_d) { if (down) buttons |= BTN_RIGHT; else buttons &= ~BTN_RIGHT; }
                if (k == SDLK_w) { if (down) buttons |= BTN_JUMP; else buttons &= ~BTN_JUMP; }
                if (k == SDLK_j) { if (down) buttons |= BTN_PUNCH; else buttons &= ~BTN_PUNCH; }
                if (k == SDLK_k) { if (down) buttons |= BTN_KICK; else buttons &= ~BTN_KICK; }
                if (k == SDLK_s) { if (down) buttons |= BTN_BLOCK; else buttons &= ~BTN_BLOCK; }
                // send immediately on key events (best-effort)
                send_input(buttons, seq++);
            }
        }

        // periodic send (in case of no events)
        uint32_t now = SDL_GetTicks();
        if (now - last_send > 50) { send_input(buttons, seq++); last_send = now; }

        // render state
        pthread_mutex_lock(&state_mutex);
        GameStatePacket gs = current_state;
        pthread_mutex_unlock(&state_mutex);

        SDL_SetRenderDrawColor(ren, 30, 30, 40, 255); SDL_RenderClear(ren);

        // draw ground
        SDL_SetRenderDrawColor(ren, 50, 50, 50, 255); SDL_Rect ground = {0, 380, 800, 70}; SDL_RenderFillRect(ren, &ground);

        // p1
        SDL_Rect p1 = { gs.p1_x - 20, gs.p1_y - 48, 40, 48 };
        SDL_SetRenderDrawColor(ren, 80, 180, 255, 255); SDL_RenderFillRect(ren, &p1);
        // p1 hp bar
        SDL_Rect hp1bg = {20, 20, 300, 18}; SDL_SetRenderDrawColor(ren, 80,80,80,255); SDL_RenderFillRect(ren, &hp1bg);
        SDL_Rect hp1 = {20,20, (int)(3*gs.p1_hp), 18}; SDL_SetRenderDrawColor(ren, 80,220,100,255); SDL_RenderFillRect(ren, &hp1);

        // p2
        SDL_Rect p2 = { gs.p2_x - 20, gs.p2_y - 48, 40, 48 };
        SDL_SetRenderDrawColor(ren, 220,100,120,255); SDL_RenderFillRect(ren, &p2);
        SDL_Rect hp2bg = {480, 20, 300, 18}; SDL_SetRenderDrawColor(ren, 80,80,80,255); SDL_RenderFillRect(ren, &hp2bg);
        SDL_Rect hp2 = {480 + (300 - (int)(3*gs.p2_hp)), 20, (int)(3*gs.p2_hp), 18}; SDL_SetRenderDrawColor(ren, 220,80,80,255); SDL_RenderFillRect(ren, &hp2);

        // draw labels
        // simple text replacement not available; skip

        SDL_RenderPresent(ren);
        SDL_Delay(16);
    }

    SDL_DestroyRenderer(ren); SDL_DestroyWindow(win); SDL_Quit();
    close(sockfd);
    pthread_join(netthread, NULL);
    return 0;
}


// ========================= Makefile =========================

// ========================= README.md =========================

/*
Fighting Game - Cliente/Servidor (C + SDL2)

Resumo:
 - Servidor autoritativo aceita até 2 players.
 - Clientes conectam, recebem um id (1 ou 2) e enviam inputs.
 - Servidor executa a lógica a 60Hz e transmite o estado para ambos.

Compilação (Ubuntu/Debian):
 sudo apt update && sudo apt install build-essential libsdl2-dev
 make

Execução:
 1) ./server
 2) ./client 127.0.0.1  (abra duas janelas clientes para testar)

Controles (cliente):
 - A / D : mover
 - W : pular
 - J : soco
 - K : chute
 - S : block

Observações:
 - Este é um exemplo educacional. Em produção, considere UDP com pacotes reconstrutíveis, compressão, autenticação, tratamento de perda de pacotes, rollback para jogos de luta, e proteção contra exploits.
*/
