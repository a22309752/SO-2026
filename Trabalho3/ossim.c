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
#include <pthread.h>

static int keep_running = 1;

// Lock comum para proteger as estruturas partilhadas
static pthread_mutex_t state_lock = PTHREAD_MUTEX_INITIALIZER;
// Variavel de condicao para aguardar processos
static pthread_cond_t ready_cond = PTHREAD_COND_INITIALIZER;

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

// Recursos partilhados pelas threads
typedef struct {

    queue_t *ready_queue;
    queue_t *command_queue;
    queue_t *blocked_queue;

    frame_table_t *frame_table;
    swap_hash_t *swap;

    pcb_t **cpu_tasks;

    int num_cores;
    int server_fd;
    int threshold;
    int num_vpages;

} simulator_t;


// Argumentos de cada core
typedef struct {

    simulator_t *sim;
    int core_id;

} core_args_t;

// THREAD RESPONSAVEL POR UM CORE
void *core_worker(void *arg) {

    core_args_t *args = (core_args_t *)arg;

    simulator_t *sim = args->sim;
    int core_id = args->core_id;

    printf("[CORE WORKER %d] Thread iniciada\n", core_id);

    while (1) {

        pthread_mutex_lock(&state_lock);

        // Espera enquanto o core estiver livre
        // e nao existirem processos na ready_queue
        while (keep_running &&
               sim->cpu_tasks[core_id] == NULL &&
               sim->ready_queue->head == NULL) {

            printf("[CORE %d] Ready queue vazia | A aguardar\n",
                   core_id);

            pthread_cond_wait(&ready_cond, &state_lock);

            if (keep_running) {

                printf("[CORE %d] Acordou | Ready queue: %zd processos\n",
                       core_id, sim->ready_queue->size);
            }
        }

        // Verifica se o simulador deve terminar
        if (!keep_running) {

            pthread_mutex_unlock(&state_lock);
            break;
        }

        uint32_t now = now_ms();

        ssize_t previous_size = sim->ready_queue->size;

        // Executa o escalonador
        int placed = scheduler(
            now,
            sim->ready_queue,
            sim->command_queue,
            &sim->cpu_tasks[core_id]
        );

        pcb_t *task = sim->cpu_tasks[core_id];

        if (placed && task != NULL) {

            printf("[CORE %d] Tempo: %u ms | PID: %d | Restante: %u ms\n",
                   core_id,
                   now,
                   task->pid,
                   task->time_ms - task->ellapsed_time_ms);

            // Acessos a memoria apenas no inicio do burst
            if (task->ellapsed_time_ms == 0) {

                handle_pages(
                    task,
                    sim->frame_table,
                    sim->swap,
                    sim->threshold
                );
            }
        }

        // Acorda outros cores se surgirem processos na fila
        if (sim->ready_queue->size > previous_size) {

            pthread_cond_broadcast(&ready_cond);
        }

        pthread_mutex_unlock(&state_lock);

        usleep(TICKS_MS * 1000);
    }

    printf("[CORE WORKER %d] Thread terminada\n", core_id);

    return NULL;
}

// THREAD RESPONSAVEL PELOS COMANDOS
void *command_worker(void *arg) {

    simulator_t *sim = (simulator_t *)arg;

    uint32_t last_boost_ms = 0;

    printf("[COMMAND WORKER] Thread iniciada\n");

    while (1) {

        pthread_mutex_lock(&state_lock);

        if (!keep_running) {

            pthread_mutex_unlock(&state_lock);
            break;
        }

        uint32_t now = now_ms();

        ssize_t previous_size = sim->ready_queue->size;

        // Recebe os comandos das aplicacoes
        check_new_commands(
            sim->command_queue,
            sim->blocked_queue,
            sim->ready_queue,
            sim->server_fd,
            now,
            sim->frame_table,
            sim->swap,
            sim->num_vpages
        );

        if (sim->ready_queue->size > previous_size) {

            printf("[COMMAND WORKER] Tempo: %u ms | Ready queue: %zd processos\n",
                now,
                sim->ready_queue->size);

            // Acorda os cores que aguardam processos
            pthread_cond_broadcast(&ready_cond);

            printf("[COMMAND WORKER] Cores notificados\n");
        }
        // PRIORITY BOOST DO MLFQ
        if (strcmp(get_sched_algo_str(), "MLFQ") == 0 &&
            now - last_boost_ms >= MLFQ_BOOST_MS) {

            priority_boost(
                sim->ready_queue,
                sim->command_queue,
                sim->blocked_queue,
                sim->cpu_tasks,
                sim->num_cores
            );

            last_boost_ms = now;
        }

        pthread_mutex_unlock(&state_lock);

        usleep(TICKS_MS * 1000);
    }

    printf("[COMMAND WORKER] Thread terminada\n");

    return NULL;
}
// THREAD RESPONSAVEL PELOS PROCESSOS BLOQUEADOS
void *block_worker(void *arg) {

    simulator_t *sim = (simulator_t *)arg;

    printf("[BLOCK WORKER] Thread iniciada\n");

    while (1) {

        pthread_mutex_lock(&state_lock);

        if (!keep_running) {

            pthread_mutex_unlock(&state_lock);
            break;
        }

        uint32_t now = now_ms();

        ssize_t previous_size = sim->blocked_queue->size;

        // Verifica os processos bloqueados
        check_blocked_queue(
            sim->blocked_queue,
            sim->command_queue,
            now
        );

        if (sim->blocked_queue->size < previous_size) {

            printf("[BLOCK WORKER] Tempo: %u ms | Bloqueios terminados: %zd\n",
                   now,
                   previous_size - sim->blocked_queue->size);
        }

        pthread_mutex_unlock(&state_lock);

        usleep(TICKS_MS * 1000);
    }

    printf("[BLOCK WORKER] Thread terminada\n");

    return NULL;
}

// Libertacao dos recursos depois de todas as threads terminarem.
static void destroy_frame_table(frame_table_t *ft) {
    if (ft == NULL) return;
    free(ft->free_stack.ids);
    free(ft->eviction_order.ids);
    free(ft->frames);
    free(ft);
}

static void destroy_task(pcb_t *task) {
    if (task == NULL) return;
    close(task->sockfd);
    free(task->page_table.ptes);
    free(task);
}

static void destroy_pending_queue(queue_t *q) {
    pcb_t *task;
    while ((task = dequeue_pcb(q)) != NULL) {
        destroy_task(task);
    }
}

int main(int argc, char *argv[]) {

    int num_vpages = 16;
    int num_pframes = 10;
    int min_pages_threshold = 3;
    int num_cores = 1;

    int res = parse_args(
        argc,
        argv,
        &num_vpages,
        &num_pframes,
        &min_pages_threshold,
        &num_cores
    );

    if (res > 0) return EXIT_SUCCESS;
    if (res < 0) return EXIT_FAILURE;

    // A reserva deve permitir pelo menos uma frame livre antes de cada pedido.
    if (min_pages_threshold < 1 || min_pages_threshold > num_pframes) {
        fprintf(stderr, "Error: --threshold must be between 1 and --pframes (%d)\n",
                num_pframes);
        return EXIT_FAILURE;
    }

    // Reserva os sinais de encerramento para o main
    sigset_t signals;

    sigemptyset(&signals);
    sigaddset(&signals, SIGINT);
    sigaddset(&signals, SIGTERM);

    int rc = pthread_sigmask(SIG_BLOCK, &signals, NULL);

    if (rc != 0) {
        fprintf(stderr, "Erro nos sinais: %s\n", strerror(rc));
        return EXIT_FAILURE;
    }

    signal(SIGINT, SIG_DFL);
    signal(SIGTERM, SIG_DFL);

    printf("OSSIM: scheduler=%s, eviction=%s, vpages=%d, pframes=%d, threshold=%d, cores=%d\n",
           get_sched_algo_str(),
           get_eviction_algo_str(),
           num_vpages,
           num_pframes,
           min_pages_threshold,
           num_cores);

    // Filas partilhadas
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
        destroy_frame_table(frame_table);
        return EXIT_FAILURE;
    }

    printf("Scheduler server listening on %s...\n", SOCKET_PATH);

    reset_time();

    // Processos atualmente em execucao nos cores
    pcb_t **cpu_tasks = calloc(num_cores, sizeof(pcb_t *));

    // Identificadores das threads dos cores
    pthread_t *core_threads = calloc(num_cores, sizeof(pthread_t));

    // Argumentos individuais de cada core
    core_args_t *core_args = calloc(num_cores, sizeof(core_args_t));

    if (cpu_tasks == NULL ||
        core_threads == NULL ||
        core_args == NULL) {

        fprintf(stderr, "Erro ao reservar memoria para os cores\n");

        free(cpu_tasks);
        free(core_threads);
        free(core_args);

        close(server_fd);
        unlink(SOCKET_PATH);
        destroy_swap(&swap);
        destroy_frame_table(frame_table);

        return EXIT_FAILURE;
    }

    // Recursos partilhados pelas threads
    simulator_t sim = {

        .ready_queue = &ready_queue,
        .command_queue = &command_queue,
        .blocked_queue = &blocked_queue,

        .frame_table = frame_table,
        .swap = &swap,

        .cpu_tasks = cpu_tasks,

        .num_cores = num_cores,
        .server_fd = server_fd,
        .threshold = min_pages_threshold,
        .num_vpages = num_vpages
    };

    pthread_t command_thread;
    pthread_t block_thread;

    int command_created = 0;
    int block_created = 0;
    int cores_created = 0;
    int result = EXIT_FAILURE;

    // Cria a thread dos comandos
    rc = pthread_create(
        &command_thread,
        NULL,
        command_worker,
        &sim
    );

    if (rc != 0) {

        fprintf(stderr, "Erro no command worker: %s\n", strerror(rc));
        goto stop_workers;
    }

    command_created = 1;

    // Cria a thread dos bloqueios
    rc = pthread_create(
        &block_thread,
        NULL,
        block_worker,
        &sim
    );

    if (rc != 0) {

        fprintf(stderr, "Erro no block worker: %s\n", strerror(rc));
        goto stop_workers;
    }

    block_created = 1;

    // Cria uma thread para cada core
    for (int i = 0; i < num_cores; i++) {

        core_args[i].sim = &sim;
        core_args[i].core_id = i;

        rc = pthread_create(
            &core_threads[i],
            NULL,
            core_worker,
            &core_args[i]
        );

        if (rc != 0) {

            fprintf(stderr, "Erro no core %d: %s\n",
                    i, strerror(rc));

            goto stop_workers;
        }

        cores_created++;
    }

    printf("[MAIN] %d threads de trabalho criadas\n",
           num_cores + 2);

    // Espera pelo sinal de encerramento
    int sig;

    rc = sigwait(&signals, &sig);

    if (rc == 0) {

        printf("[MAIN] Sinal %d recebido | A terminar simulador\n", sig);

        result = EXIT_SUCCESS;

    } else {

        fprintf(stderr, "Erro em sigwait: %s\n", strerror(rc));
    }

    stop_workers:

        pthread_mutex_lock(&state_lock);

        keep_running = 0;

        // Acorda todos os cores para poderem terminar
        pthread_cond_broadcast(&ready_cond);

        pthread_mutex_unlock(&state_lock);

    // Espera pelo fim de todas as threads dos cores
    for (int i = 0; i < cores_created; i++) {

        pthread_join(core_threads[i], NULL);
    }

    // Espera pelas restantes threads
    if (command_created) {
        pthread_join(command_thread, NULL);
    }

    if (block_created) {
        pthread_join(block_thread, NULL);
    }

    printf("[MAIN] Todas as threads terminaram\n");

    // Limpeza dos recursos
    close(server_fd);
    unlink(SOCKET_PATH);

    // Nenhum worker pode aceder aos PCBs ou a memoria a partir daqui.
    // Liberta tambem processos ainda ativos num encerramento antecipado.
    destroy_pending_queue(&ready_queue);
    destroy_pending_queue(&command_queue);
    destroy_pending_queue(&blocked_queue);
    for (int i = 0; i < num_cores; i++) {
        destroy_task(cpu_tasks[i]);
    }
    destroy_swap(&swap);
    destroy_frame_table(frame_table);

    free(cpu_tasks);
    free(core_threads);
    free(core_args);

    pthread_cond_destroy(&ready_cond);
    pthread_mutex_destroy(&state_lock);


    printf("[MAIN] Shutdown complete\n");

    return result;
}
