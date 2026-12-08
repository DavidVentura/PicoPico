// One file over plain HTTP/1.0 from a catalogue server, which always says how long a body is. The console and the PC
// fetch with the same code: BSD sockets are lwIP's API as well as the PC's.
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include "cart_storage.h"
#include "network.h"

// a catalogue on the local network answers at once or not at all, and the screen waits on it
#define HTTP_TIMEOUT_S 5
#define HTTP_CONNECT_SLICE_MS 20

typedef void (*HttpChunk)(void* context, uint32_t got, uint32_t total);

// http://host[:port]/path, the only kind of URL a catalogue has
static bool http_url_parse(const char* url, char* host, size_t host_size, char* port, size_t port_size, const char** path) {
    const char* prefix = "http://";
    if (strncmp(url, prefix, strlen(prefix)) != 0) return false;
    const char* at = url + strlen(prefix);
    const char* slash = strchr(at, '/');
    *path = slash ? slash : "/";
    size_t authority = slash ? (size_t)(slash - at) : strlen(at);
    const char* colon = memchr(at, ':', authority);
    size_t host_len = colon ? (size_t)(colon - at) : authority;
    if (host_len == 0 || host_len >= host_size) return false;
    memcpy(host, at, host_len);
    host[host_len] = 0;
    snprintf(port, port_size, "%.*s", colon ? (int)(authority - host_len - 1) : 2, colon ? colon + 1 : "80");
    return true;
}

// a blocking connect waits out TCP's own retries, far longer than HTTP_TIMEOUT_S, when the server is gone
static bool http_connect_within_timeout(int sock, const struct addrinfo* address) {
    int flags = fcntl(sock, F_GETFL, 0);
    if (flags < 0 || fcntl(sock, F_SETFL, flags | O_NONBLOCK) != 0) return false;
    if (connect(sock, address->ai_addr, address->ai_addrlen) != 0 && errno != EINPROGRESS) return false;
    uint32_t deadline = now() + HTTP_TIMEOUT_S * 1000;
    for (;;) {
        // the 3DS's SO_ERROR still reads its own untranslated "in progress" once connected, so whether the connect
        // finished is asked as whether the socket has a peer
        struct sockaddr_storage peer;
        socklen_t peer_len = sizeof(peer);
        if (getpeername(sock, (struct sockaddr*)&peer, &peer_len) == 0) return fcntl(sock, F_SETFL, flags) == 0;
        if ((int32_t)(now() - deadline) >= 0) return false;
        fd_set writable;
        FD_ZERO(&writable);
        FD_SET(sock, &writable);
        // the 3DS's select can miss a connect that finished and sleep out its whole wait, so it waits in short
        // slices; writable without a peer is a connect that failed
        struct timeval slice = {.tv_usec = HTTP_CONNECT_SLICE_MS * 1000};
        int ready = select(sock + 1, NULL, &writable, NULL, &slice);
        if (ready < 0) return false;
        if (ready == 1 && getpeername(sock, (struct sockaddr*)&peer, &peer_len) != 0) return false;
    }
}

// a receive that waits at most HTTP_TIMEOUT_S for something to arrive; the 3DS's sockets take no SO_RCVTIMEO
static ssize_t http_recv(int sock, void* buffer, size_t size) {
    fd_set readable;
    FD_ZERO(&readable);
    FD_SET(sock, &readable);
    struct timeval timeout = {.tv_sec = HTTP_TIMEOUT_S};
    if (select(sock + 1, &readable, NULL, NULL, &timeout) != 1) return -1;
    return recv(sock, buffer, size, 0);
}

static int http_connect(const char* host, const char* port) {
    struct addrinfo hints = {.ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM}, *found;
    if (getaddrinfo(host, port, &hints, &found) != 0) return -1;
    int sock = -1;
    for (struct addrinfo* a = found; a != NULL && sock < 0; a = a->ai_next) {
        sock = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (sock < 0) continue;
        if (!http_connect_within_timeout(sock, a)) {
            close(sock);
            sock = -1;
        }
    }
    freeaddrinfo(found);
    return sock;
}

// reads the status line and headers, a byte at a time so nothing of the body is taken with them
static bool http_read_head(int sock, int* status, long* length) {
    char line[512];
    size_t len = 0;
    *status = 0;
    *length = -1;
    for (;;) {
        char c;
        if (http_recv(sock, &c, 1) != 1) return false;
        if (c != '\n') {
            if (len + 1 < sizeof(line)) line[len++] = c;
            continue;
        }
        if (len > 0 && line[len - 1] == '\r') len--;
        line[len] = 0;
        if (len == 0) return *status != 0;
        if (*status == 0 && sscanf(line, "HTTP/%*s %d", status) != 1) return false;
        if (strncasecmp(line, "content-length:", 15) == 0) *length = atol(line + 15);
        len = 0;
    }
}

// GETs url into bulk_alloc'd memory, refusing bodies over limit; chunk, when given, hears of each piece received
static FetchResult http_get(const char* url, uint32_t limit, HttpBody* out, HttpChunk chunk, void* context) {
    *out = (HttpBody){0};
    char host[256], port[8];
    const char* path;
    if (!http_url_parse(url, host, sizeof(host), port, sizeof(port), &path)) return FETCH_FAILED;
    int sock = http_connect(host, port);
    if (sock < 0) return FETCH_FAILED;
    char request[1024];
    int request_len = snprintf(request, sizeof(request), "GET %s HTTP/1.0\r\nHost: %s\r\n\r\n", path, host);
    int status;
    long length;
    FetchResult result = FETCH_OK;
    if (send(sock, request, request_len, 0) != request_len || !http_read_head(sock, &status, &length)) result = FETCH_FAILED;
    else if (status == 404) result = FETCH_NOT_FOUND;
    else if (status != 200 || length <= 0) result = FETCH_FAILED;
    else if (length > limit) result = FETCH_TOO_LARGE;
    uint8_t* data = NULL;
    if (result == FETCH_OK) {
        data = bulk_alloc(length + 1);
        if (data == NULL) result = FETCH_NO_MEMORY;
    }
    uint32_t got = 0;
    while (result == FETCH_OK && got < length) {
        ssize_t n = http_recv(sock, data + got, MIN(length - got, 4096));
        if (n <= 0) {
            result = FETCH_FAILED;
            break;
        }
        got += n;
        if (chunk) chunk(context, got, length);
    }
    close(sock);
    if (result != FETCH_OK) {
        free(data);
        return result;
    }
    // text bodies can be read as strings
    data[got] = 0;
    *out = (HttpBody){data, got};
    return FETCH_OK;
}
