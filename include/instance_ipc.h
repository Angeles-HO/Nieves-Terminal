#ifndef NIEVES_INSTANCE_IPC_H
#define NIEVES_INSTANCE_IPC_H

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static inline int nieves_instance_available(void)
{
    const char *path = getenv("NIEVES_APP_SOCKET"), *tab = getenv("NIEVES_TAB_ID");
    return path != NULL && *path != '\0' && tab != NULL && *tab != '\0';
}

static inline int nieves_instance_connect(void)
{
    const char *path = getenv("NIEVES_APP_SOCKET");
    struct sockaddr_un address = {0};
    int descriptor;
    if (!nieves_instance_available() || strlen(path) >= sizeof(address.sun_path)) {
        errno = EINVAL;
        return -1;
    }
    descriptor = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (descriptor < 0) return -1;
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path, path, strlen(path) + 1);
    if (connect(descriptor, (struct sockaddr *)&address, sizeof(address)) != 0) {
        int saved = errno;
        close(descriptor);
        errno = saved;
        return -1;
    }
    return descriptor;
}

static inline ssize_t nieves_instance_send(int descriptor, const void *data, size_t length, int flags, int passed_fd)
{
    const char *tab = getenv("NIEVES_TAB_ID");
    struct iovec parts[3];
    struct msghdr message = {0};
    union { struct cmsghdr alignment; char bytes[CMSG_SPACE(sizeof(int))]; } control = {0};
    ssize_t sent;
    if (tab == NULL || strlen(tab) != 36) { errno = EINVAL; return -1; }
    parts[0].iov_base = (void *)tab; parts[0].iov_len = 36;
    parts[1].iov_base = (void *)"\n"; parts[1].iov_len = 1;
    parts[2].iov_base = (void *)data; parts[2].iov_len = length;
    message.msg_iov = parts; message.msg_iovlen = 3;
    if (passed_fd >= 0) {
        struct cmsghdr *header;
        message.msg_control = control.bytes; message.msg_controllen = sizeof(control.bytes);
        header = CMSG_FIRSTHDR(&message);
        header->cmsg_level = SOL_SOCKET; header->cmsg_type = SCM_RIGHTS; header->cmsg_len = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(header), &passed_fd, sizeof(passed_fd));
    }
    sent = sendmsg(descriptor, &message, flags | MSG_NOSIGNAL);
    return sent == (ssize_t)(length + 37) ? (ssize_t)length : -1;
}

static inline ssize_t nieves_instance_receive(int descriptor, void *data, size_t capacity, int timeout_ms)
{
    char response[16384];
    struct pollfd input = {descriptor, POLLIN, 0};
    int ready;
    ssize_t length;
    do ready = poll(&input, 1, timeout_ms); while (ready < 0 && errno == EINTR);
    if (ready == 0) { errno = ETIMEDOUT; return -1; }
    if (ready < 0) return -1;
    length = recv(descriptor, response, sizeof(response), 0);
    if (length < 0) return -1;
    if (length == (ssize_t)strlen("err tab_not_found") &&
        memcmp(response, "err tab_not_found", (size_t)length) == 0) {
        fputs("Nieves: tab_not_found\n", stderr);
        errno = ENOENT;
        return -1;
    }
    if (length == (ssize_t)strlen("err invalid_request") &&
        memcmp(response, "err invalid_request", (size_t)length) == 0) {
        fputs("Nieves: invalid_request\n", stderr);
        errno = EINVAL;
        return -1;
    }
    if ((size_t)length > capacity) { errno = EMSGSIZE; return -1; }
    memcpy(data, response, (size_t)length);
    return length;
}

#endif