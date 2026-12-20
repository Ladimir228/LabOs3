#ifndef SHARED_H
#define SHARED_H

#include <errno.h>
#include <fcntl.h>
#include <semaphore.h>
#include <stddef.h>
#include <stdio.h>
#include <sys/mman.h>
#include <unistd.h>

#define BUFFER_SIZE 256
#define NAME_SIZE 96

typedef struct {
    size_t length;
    int eof;
    char buffer[BUFFER_SIZE];
} Packet;

typedef struct {
    Packet p1;   // parent -> child1
    Packet mid;  // child1 -> child2
    Packet p2;   // child2 -> parent
} Shared;

// Child processes open the object created by parent.
static inline Shared *open_shared(const char *name) {
    int fd = shm_open(name, O_RDWR, 0);
    if (fd == -1) {
        perror("shm_open");
        return MAP_FAILED;
    }

    Shared *sh = mmap(NULL, sizeof(Shared), PROT_READ | PROT_WRITE,
                      MAP_SHARED, fd, 0);
    if (sh == MAP_FAILED) {
        perror("mmap");
    }
    if (close(fd) == -1) {
        perror("close");
        if (sh != MAP_FAILED && munmap(sh, sizeof(Shared)) == -1) {
            perror("munmap");
        }
        return MAP_FAILED;
    }
    return sh;
}

static inline int wait_sem(sem_t *sem) {
    int result;
    do {
        result = sem_wait(sem);
    } while (result == -1 && errno == EINTR);
    if (result == -1) {
        perror("sem_wait");
    }
    return result;
}

static inline int post_sem(sem_t *sem) {
    if (sem_post(sem) == -1) {
        perror("sem_post");
        return -1;
    }
    return 0;
}

static inline int close_sem(sem_t *sem) {
    if (sem != SEM_FAILED && sem_close(sem) == -1) {
        perror("sem_close");
        return -1;
    }
    return 0;
}

static inline int close_shared(Shared *sh) {
    if (sh != MAP_FAILED && munmap(sh, sizeof(Shared)) == -1) {
        perror("munmap");
        return -1;
    }
    return 0;
}

#endif
