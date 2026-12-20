#include "shared.h"

int main(int argc, char *argv[]) {
    if (argc != 4) {
        fprintf(stderr, "Usage: child1 shm_name sem_in sem_out\n");
        return 1;
    }

    Shared *sh = open_shared(argv[1]);
    if (sh == MAP_FAILED) {
        return 1;
    }

    sem_t *sem_in = sem_open(argv[2], 0);
    sem_t *sem_out = SEM_FAILED;
    int result = 1;

    if (sem_in == SEM_FAILED) {
        perror("sem_open child1 input");
        goto cleanup;
    }
    sem_out = sem_open(argv[3], 0);
    if (sem_out == SEM_FAILED) {
        perror("sem_open child1 output");
        goto cleanup;
    }

    for (;;) {
        if (wait_sem(sem_in) == -1) {
            break;
        }

        // The algorithm is the same as in lab 1.
        sh->mid = sh->p1;
        for (size_t i = 0; i < sh->mid.length; i++) {
            if (sh->mid.buffer[i] >= 'A' && sh->mid.buffer[i] <= 'Z') {
                sh->mid.buffer[i] = sh->mid.buffer[i] - 'A' + 'a';
            }
        }

        int eof = sh->mid.eof;
        if (post_sem(sem_out) == -1) {
            break;
        }
        if (eof) {
            result = 0;
            break;
        }
    }

cleanup:
    if (close_sem(sem_in) == -1) result = 1;
    if (close_sem(sem_out) == -1) result = 1;
    if (close_shared(sh) == -1) result = 1;
    return result;
}
