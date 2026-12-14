#include "ddp.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

static int g_sockfd = -1;

void ddp_close(void)
{
    if (g_sockfd >= 0) {
        close(g_sockfd);
        g_sockfd = -1;
    }
}

static int ensure_socket(void)
{
    if (g_sockfd >= 0)
        return g_sockfd;
    g_sockfd = socket(AF_INET, SOCK_DGRAM, 0);
    if (g_sockfd >= 0) {
        struct timeval sndTimeout = {.tv_sec = 0, .tv_usec = 5000};
        setsockopt(g_sockfd, SOL_SOCKET, SO_SNDTIMEO, &sndTimeout, sizeof(sndTimeout));
    }
    return g_sockfd;
}

bool ddp_send_rgb(const char *host, uint16_t port, const uint8_t *rgb, int numLeds)
{
    if (!host || !*host || numLeds <= 0)
        return false;
    if (numLeds > DDP_MAX_LEDS)
        numLeds = DDP_MAX_LEDS;

    int sockfd = ensure_socket();
    if (sockfd < 0)
        return false;

    struct sockaddr_in destAddr;
    memset(&destAddr, 0, sizeof(destAddr));
    destAddr.sin_family = AF_INET;
    destAddr.sin_port = htons(port);
    if (inet_pton(AF_INET, host, &destAddr.sin_addr) != 1)
        return false;

    int dataSize = numLeds * 3;
    uint8_t packet[DDP_HEADER_SIZE + 3 * DDP_MAX_LEDS];
    packet[0] = 0x40 | 0x01;
    packet[1] = 0;
    packet[2] = 0x0B;
    packet[3] = 0x01;
    packet[4] = packet[5] = packet[6] = packet[7] = 0;
    packet[8] = (uint8_t)((dataSize >> 8) & 0xFF);
    packet[9] = (uint8_t)(dataSize & 0xFF);
    memcpy(packet + DDP_HEADER_SIZE, rgb, (size_t)dataSize);

    sendto(sockfd, packet, (size_t)(DDP_HEADER_SIZE + dataSize), 0,
           (struct sockaddr *)&destAddr, sizeof(destAddr));
    return true;
}