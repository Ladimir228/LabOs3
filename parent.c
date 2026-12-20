#define _POSIX_C_SOURCE 200809L
#include "shared.h"
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <time.h>

static volatile sig_atomic_t interrupted = 0;

static void on_signal(int sig) {
    interrupted = sig;
}

static pid_t start_child(const char *path, const char *name,
                         const char *shm, const char *in, const char *out) {
    pid_t pid = fork();
    if (pid == -1) {
        perror("fork");
    } else if (pid == 0) {
        // До exec дочерний процесс наследует обработчики родителя.
        struct sigaction action = {0};
        action.sa_handler = SIG_DFL;
        if (sigemptyset(&action.sa_mask) == -1 ||
            sigaction(SIGINT, &action, NULL) == -1 ||
            sigaction(SIGTERM, &action, NULL) == -1) {
            perror("sigaction child");
            _exit(1);
        }
        // SIGTERM мог прийти сразу после fork, до сброса обработчиков.
        if (interrupted) _exit(1);
        execl(path, name, shm, in, out, (char *)NULL);
        perror(path);
        _exit(1);
    }
    return pid;
}

// До отправки EOF завершение любого из детей означает ошибку.
static int check_child(pid_t *pid, int eof) {
    if (*pid <= 0) return 0;
    int status;
    pid_t r = waitpid(*pid, &status, WNOHANG);
    if (r == -1) {
        if (errno == EINTR) return 0;
        perror("waitpid");
        if (errno == ECHILD) *pid = -1;
        return -1;
    }
    if (r > 0) {
        *pid = -1;
        if (!eof || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
            fprintf(stderr, "Child process stopped unexpectedly\n");
            return -1;
        }
    }
    return 0;
}

static int wait_answer(sem_t *sem, pid_t *c1, pid_t *c2, int eof) {
    while (!interrupted) {
        struct timespec deadline;
        if (clock_gettime(CLOCK_REALTIME, &deadline) == -1) {
            perror("clock_gettime");
            return -1;
        }
        deadline.tv_sec++;
        if (sem_timedwait(sem, &deadline) == 0) return 0;
        if (errno == EINTR) continue;
        if (errno != ETIMEDOUT) {
            perror("sem_timedwait");
            return -1;
        }
        if (check_child(c1, eof) == -1 || check_child(c2, eof) == -1) {
            return -1;
        }
        if (*c1 <= 0 && *c2 <= 0) {
            // Оба процесса завершились. Проверяем последний сигнал о готовности.
            if (sem_trywait(sem) == 0) return 0;
            perror("sem_trywait final answer");
            return -1;
        }
    }
    return -1;
}

static int write_all(const char *buf, size_t n) {
    size_t sent = 0;
    while (sent < n && !interrupted) {
        ssize_t written = write(STDOUT_FILENO, buf + sent, n - sent);
        if (written > 0) {
            sent += (size_t)written;
        } else if (written == -1 && errno == EINTR) {
            continue;
        } else {
            if (written == 0) errno = EIO;
            perror("write stdout");
            return -1;
        }
    }
    return interrupted ? -1 : 0;
}

static int finish_child(pid_t pid, int terminate) {
    if (pid <= 0) return 0;
    if (terminate && kill(pid, SIGTERM) == -1 && errno != ESRCH) {
        perror("kill");
        return -1;
    }
    int status;
    pid_t r;
    do {
        r = waitpid(pid, &status, 0);
    } while (r == -1 && errno == EINTR);
    if (r == -1) {
        perror("waitpid");
        return -1;
    }
    if (!terminate && (!WIFEXITED(status) || WEXITSTATUS(status) != 0)) {
        fprintf(stderr, "Child process failed\n");
        return -1;
    }
    return 0;
}

int main(void) {
    char shm_name[NAME_SIZE];
    char sem_name[3][NAME_SIZE];
    sem_t *sem[3] = {SEM_FAILED, SEM_FAILED, SEM_FAILED};
    Shared *sh = MAP_FAILED;
    int fd = -1;
    int shm_created = 0;
    pid_t c1 = -1, c2 = -1;
    int result = 1;

    struct sigaction action = {0};
    action.sa_handler = on_signal;
    if (sigemptyset(&action.sa_mask) == -1 ||
        sigaction(SIGINT, &action, NULL) == -1 ||
        sigaction(SIGTERM, &action, NULL) == -1) {
        perror("sigaction");
        return 1;
    }
    action.sa_handler = SIG_IGN;
    if (sigaction(SIGPIPE, &action, NULL) == -1) {
        perror("sigaction SIGPIPE");
        return 1;
    }

    // У каждого запуска свои имена общей памяти и семафоров.
    struct timespec now;
    if (clock_gettime(CLOCK_REALTIME, &now) == -1) {
        perror("clock_gettime");
        return 1;
    }
    snprintf(shm_name, sizeof(shm_name), "/lab3_%ld_%ld_%ld_shm",
             (long)getpid(), (long)now.tv_sec, now.tv_nsec);
    for (int i = 0; i < 3; i++) {
        snprintf(sem_name[i], sizeof(sem_name[i]), "/lab3_%ld_%ld_%ld_s%d",
                 (long)getpid(), (long)now.tv_sec, now.tv_nsec, i);
    }

    fd = shm_open(shm_name, O_CREAT | O_EXCL | O_RDWR, 0600);
    if (fd == -1) {
        perror("shm_open");
        goto cleanup;
    }
    shm_created = 1;
    if (ftruncate(fd, sizeof(Shared)) == -1) {
        perror("ftruncate");
        goto cleanup;
    }
    sh = mmap(NULL, sizeof(Shared), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (sh == MAP_FAILED) {
        perror("mmap");
        goto cleanup;
    }
    if (close(fd) == -1) {
        perror("close");
        fd = -1;
        goto cleanup;
    }
    fd = -1;

    // Пока ни один пакет не готов, все три счётчика равны нулю.
    for (int i = 0; i < 3; i++) {
        sem[i] = sem_open(sem_name[i], O_CREAT | O_EXCL, 0600, 0);
        if (sem[i] == SEM_FAILED) {
            perror("sem_open");
            goto cleanup;
        }
    }

    c1 = start_child("./child1", "child1", shm_name, sem_name[0], sem_name[1]);
    if (c1 == -1) goto cleanup;
    c2 = start_child("./child2", "child2", shm_name, sem_name[1], sem_name[2]);
    if (c2 == -1) goto cleanup;

    struct pollfd input = { .fd = STDIN_FILENO, .events = POLLIN };
    while (!interrupted) {
        // Пока нет ввода, раз в секунду проверяем, живы ли оба процесса.
        int ready = poll(&input, 1, 1000);
        if (ready == -1) {
            if (errno == EINTR) continue;
            perror("poll stdin");
            goto cleanup;
        }
        if (ready == 0) {
            if (check_child(&c1, 0) == -1 || check_child(&c2, 0) == -1)
                goto cleanup;
            continue;
        }

        ssize_t n = read(STDIN_FILENO, sh->p1.buffer, BUFFER_SIZE);
        if (n == -1) {
            if (errno == EINTR) continue;
            perror("read stdin");
            goto cleanup;
        }
        sh->p1.length = (size_t)n;
        sh->p1.eof = (n == 0);

        // Следующий блок читаем только после ответа от child2.
        if (post_sem(sem[0]) == -1 ||
            wait_answer(sem[2], &c1, &c2, n == 0) == -1) {
            goto cleanup;
        }
        if (sh->p2.eof) {
            result = 0;
            break;
        }
        if (write_all(sh->p2.buffer, sh->p2.length) == -1) {
            goto cleanup;
        }
    }

cleanup:
    if (interrupted) result = 1;
    if (finish_child(c1, result != 0) == -1) result = 1;
    if (finish_child(c2, result != 0) == -1) result = 1;

    for (int i = 0; i < 3; i++) {
        if (sem[i] != SEM_FAILED) {
            if (close_sem(sem[i]) == -1) result = 1;
            if (sem_unlink(sem_name[i]) == -1) {
                perror("sem_unlink");
                result = 1;
            }
        }
    }
    if (close_shared(sh) == -1) result = 1;
    if (fd != -1 && close(fd) == -1) {
        perror("close");
        result = 1;
    }
    if (shm_created && shm_unlink(shm_name) == -1) {
        perror("shm_unlink");
        result = 1;
    }
    return result;
}
