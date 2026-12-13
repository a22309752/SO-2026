#include <stdio.h>
#include <unistd.h>
#include <string.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/errno.h>
#include <limits.h>

#include "scheduler.h"
#include "virtmem.h"
#include "msg.h"
#include "queue.h"

static volatile sig_atomic_t keep_running = 1;

void handle_signal(int sig) {
    keep_running = 0;
}

int parse_uint_arg(const char *name, const char *val, int min, int *out) {
    char *endptr;
    errno = 0;
    long v = strtol(val, &endptr, 10);

    if (errno != 0 || endptr == val || *endptr != '\0' ||
        v < min || v > INT_MAX) {

        fprintf(stderr, "Error: invalid number for %s: %s\n", name, val);
        return -1;
    }

    *out = (int)v;
    return 0;
}

int parse_args(int argc, char *argv[], int *vpages,
               int *pframes, int *threshold, int *cores) {

    for (int i = 1; i < argc; i++) {

        if (strcmp(argv[i], "--vpages") == 0) {

            if (i + 1 >= argc ||
                parse_uint_arg("--vpages", argv[++i], 1, vpages) < 0)
                return -1;

        } else if (strcmp(argv[i], "--pframes") == 0) {

            if (i + 1 >= argc ||
                parse_uint_arg("--pframes", argv[++i], 1, pframes) < 0)
                return -1;

        } else if (strcmp(argv[i], "--threshold") == 0) {

            if (i + 1 >= argc ||
                parse_uint_arg("--threshold", argv[++i], 0, threshold) < 0)
                return -1;

        } else if (strcmp(argv[i], "--vm") == 0) {

            if (i + 1 >= argc) {
                fprintf(stderr, "Error: --vm requires FIFO, RANDOM, LRU, NRU or CLOCK\n");
                return -1;
            }

            if (set_eviction_algo(argv[++i]) < 0) {
                fprintf(stderr, "Error: invalid eviction algo: %s\n", argv[i]);
                return -1;
            }

        } else if (strcmp(argv[i], "--sched") == 0) {

            if (i + 1 >= argc || set_sched_algo(argv[++i]) < 0) {
                fprintf(stderr, "Error: --sched requires FIFO, RR or MLFQ\n");
                return -1;
            }

        // MULTIPLOS CORES
        } else if (strcmp(argv[i], "--cores") == 0) {

            if (i + 1 >= argc ||
                parse_uint_arg("--cores", argv[++i], 1, cores) < 0)
                return -1;

        } else if (strcmp(argv[i], "--help") == 0) {

            printf("Usage: %s [--sched FIFO|RR|MLFQ] "
                   "[--vpages N] [--pframes N] "
                   "[--threshold N] "
                   "[--vm FIFO|RANDOM|LRU|NRU|CLOCK] "
                   "[--cores N]\n", argv[0]);

            return 1;

        } else {

            fprintf(stderr, "Unknown option: %s\nTry --help\n", argv[i]);
            return -1;
        }
    }

    return 0;
}


void handle_pages(pcb_t *task, frame_table_t *frame_table,
                  swap_hash_t *swap, int threshold) {

    for (uint32_t i = 0; i < task->requested_pages.count; i++) {

        int vpn = task->requested_pages.ids[i];
        int is_write = 0;

        if (vpn < 0) {
            is_write = 1;
            vpn = -vpn;
        }

        page_eviction(frame_table, swap, threshold);

        pte_t *pte = page_request(task, frame_table, swap, vpn);

        if (!pte)
            continue;

        pte->present = 1;
        pte->referenced = 1;
        pte->last_accessed = now_ms();

        if (is_write)
            pte->dirty = 1;
    }
}


// Reinicia as prioridades dos processos de uma fila
void boost_queue(queue_t *q) {

    queue_elem_t *current = q->head;

    while (current != NULL) {

        current->pcb->priority = 0;
        current->pcb->quantum_used_ms = 0;

        current = current->next;
    }
}


// PRIORITY BOOST DO MLFQ COM MULTIPLOS CORES
void priority_boost(queue_t *rq, queue_t *cq,
                    queue_t *bq, pcb_t **cpu_tasks,
                    int num_cores) {

    int active = rq->head != NULL ||
                 cq->head != NULL ||
                 bq->head != NULL;

    boost_queue(rq);
    boost_queue(cq);
    boost_queue(bq);

    // Reinicia as prioridades dos processos em todos os cores
    for (int i = 0; i < num_cores; i++) {

        if (cpu_tasks[i] != NULL) {

            cpu_tasks[i]->priority = 0;
            cpu_tasks[i]->quantum_used_ms = 0;

            active = 1;
        }
    }

    if (active) {

        printf("[MLFQ] PRIORITY BOOST | Todos os processos regressaram a prioridade 0\n");
    }
}


int main(int argc, char *argv[]) {

    int num_vpages = 16;
    int num_pframes = 10;
    int min_pages_threshold = 3;

    // Numero de cores por omissao
    int num_cores = 1;

    int res = parse_args(argc, argv, &num_vpages,
                         &num_pframes, &min_pages_threshold,
                         &num_cores);

    if (res > 0) return EXIT_SUCCESS;
    if (res < 0) return EXIT_FAILURE;

    signal(SIGINT, handle_signal);
    signal(SIGTERM, handle_signal);

    printf("OSSIM: scheduler=%s, eviction=%s, vpages=%d, pframes=%d, threshold=%d, cores=%d\n",
           get_sched_algo_str(),
           get_eviction_algo_str(),
           num_vpages,
           num_pframes,
           min_pages_threshold,
           num_cores);

    queue_t command_queue = {0};
    queue_t ready_queue = {0};
    queue_t blocked_queue = {0};

    frame_table_t *frame_table = create_frame_table(num_pframes);

    if (frame_table == NULL) {

        fprintf(stderr, "Failed to create frame table\n");
        return EXIT_FAILURE;
    }

    swap_hash_t swap = {0};

    int server_fd = setup_server_socket(SOCKET_PATH);

    if (server_fd < 0) {

        fprintf(stderr, "Failed to set up server socket\n");
        return EXIT_FAILURE;
    }

    printf("Scheduler server listening on %s...\n", SOCKET_PATH);

    reset_time();

    // Cria um apontador para o processo em execucao em cada core
    pcb_t **cpu_tasks = calloc(num_cores, sizeof(pcb_t *));

    if (cpu_tasks == NULL) {

        fprintf(stderr, "Erro ao criar os cores\n");

        close(server_fd);
        unlink(SOCKET_PATH);
        destroy_swap(&swap);

        return EXIT_FAILURE;
    }

    printf("[OSSIM] Numero de cores: %d\n", num_cores);

    uint32_t last_boost_ms = 0;

    while (keep_running) {

        uint32_t now = now_ms();

        check_new_commands(&command_queue, &blocked_queue,
                           &ready_queue, server_fd, now,
                           frame_table, &swap);

        check_blocked_queue(&blocked_queue, &command_queue, now);

        // PRIORITY BOOST
        if (strcmp(get_sched_algo_str(), "MLFQ") == 0 &&
            now - last_boost_ms >= MLFQ_BOOST_MS) {

            priority_boost(&ready_queue, &command_queue,
                           &blocked_queue, cpu_tasks, num_cores);

            last_boost_ms = now;
        }

        // Executa um tick em cada core
        for (int i = 0; i < num_cores; i++) {

            int placed = scheduler(now, &ready_queue,
                                   &command_queue, &cpu_tasks[i]);

            if (placed && cpu_tasks[i]) {

                printf("[CORE %d] Tempo: %u ms | PID: %d | Restante: %u ms\n",
                       i,
                       now,
                       cpu_tasks[i]->pid,
                       cpu_tasks[i]->time_ms -
                       cpu_tasks[i]->ellapsed_time_ms);

                // Trata dos acessos a memoria apenas no inicio do burst
                if (cpu_tasks[i]->ellapsed_time_ms == 0) {

                    handle_pages(cpu_tasks[i], frame_table,
                                 &swap, min_pages_threshold);
                }
            }
        }

        usleep(TICKS_MS * 1000);
    }

    printf("[Scheduler] Cleaning up and shutting down...\n");

    close(server_fd);
    unlink(SOCKET_PATH);
    destroy_swap(&swap);

    // Liberta o array de cores
    free(cpu_tasks);

    printf("[Scheduler] Shutdown complete.\n");

    return 0;
}