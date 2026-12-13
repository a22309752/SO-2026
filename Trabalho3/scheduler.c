#include "scheduler.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "msg.h"

/* TODO (opcional, tarefa 5): acrescentar "RR" a esta lista e ao enum sched_algo_en. */
static const char *SCHED_NAMES[] = { "FIFO","RR","MLFQ", NULL };
static sched_algo_en sched_algo = SCHED_FIFO;

int set_sched_algo(const char *name) {
    for (int i = 0; SCHED_NAMES[i] != NULL; i++) {
        if (strcasecmp(SCHED_NAMES[i], name) == 0) {
            sched_algo = (sched_algo_en) i;
            return sched_algo;
        }
    }
    return -1;
}

const char *get_sched_algo_str(void) {
    return SCHED_NAMES[sched_algo];
}

/** Send DONE to the application and move the finished burst to the command queue. */
void finish_burst(uint32_t current_time_ms, queue_t *cq, pcb_t *task) {
    msg_t msg = {
        .pid = task->pid,
        .request = PROCESS_REQUEST_DONE,
        .time_ms = current_time_ms
    };
    if (write(task->sockfd, &msg, sizeof(msg_t)) != sizeof(msg_t)) {
        perror("write");
    }
    enqueue_pcb(cq, task);
}

/* FIFO — não preemptivo: corre o burst até ao fim. */
int sched_fifo(uint32_t current_time_ms, queue_t *rq, queue_t *cq, pcb_t **cpu_task) {
    if (*cpu_task) {
        (*cpu_task)->ellapsed_time_ms += TICKS_MS;
        if ((*cpu_task)->ellapsed_time_ms >= (*cpu_task)->time_ms) {
            finish_burst(current_time_ms, cq, *cpu_task);
            *cpu_task = NULL;
        }
    }

    if (*cpu_task == NULL) {
        *cpu_task = dequeue_pcb(rq);
        if (*cpu_task) {
            (*cpu_task)->slice_start_ms = current_time_ms;
            return 1;
        }
    }
    return 0;
}

// ALGORITMO ROUND ROBIN
int sched_rr(uint32_t current_time_ms, queue_t *rq,
             queue_t *cq, pcb_t **cpu_task) {

    if (*cpu_task) {

        (*cpu_task)->ellapsed_time_ms += TICKS_MS;

        // Contabiliza o tempo de CPU utilizado neste quantum
        (*cpu_task)->quantum_used_ms += TICKS_MS;

        // Verifica se o burst terminou
        if ((*cpu_task)->ellapsed_time_ms >= (*cpu_task)->time_ms) {

            printf("[RR] PID %d | Burst terminado | Tempo executado: %u ms\n",
                   (*cpu_task)->pid,
                   (*cpu_task)->ellapsed_time_ms);

            (*cpu_task)->quantum_used_ms = 0;

            finish_burst(current_time_ms, cq, *cpu_task);
            *cpu_task = NULL;
        }

        // Verifica se o quantum terminou
        else if ((*cpu_task)->quantum_used_ms >= TIME_SLICE_MS) {

            printf("[RR] PID %d | Quantum terminado | Quantum utilizado: %u ms | Executado: %u/%u ms | Restante: %u ms\n",
                   (*cpu_task)->pid,
                   (*cpu_task)->quantum_used_ms,
                   (*cpu_task)->ellapsed_time_ms,
                   (*cpu_task)->time_ms,
                   (*cpu_task)->time_ms - (*cpu_task)->ellapsed_time_ms);

            // Reinicia o contador do quantum
            (*cpu_task)->quantum_used_ms = 0;

            // Recoloca o processo no final da ready_queue
            enqueue_pcb(rq, *cpu_task);

            printf("[RR] PID %d | Recolocado no final da ready_queue\n",
                   (*cpu_task)->pid);

            *cpu_task = NULL;
        }
    }

    // Escolhe o proximo processo se o CPU estiver livre
    if (*cpu_task == NULL) {

        *cpu_task = dequeue_pcb(rq);

        if (*cpu_task) {

            // Inicia um novo quantum
            (*cpu_task)->slice_start_ms = current_time_ms;
            (*cpu_task)->quantum_used_ms = 0;

            printf("[RR] PID %d | Entrou no CPU | Quantum: %d ms | Restante: %u ms\n",
                   (*cpu_task)->pid,
                   TIME_SLICE_MS,
                   (*cpu_task)->time_ms - (*cpu_task)->ellapsed_time_ms);

            return 1;
        }
    }

    return 0;
}
// Seleciona o processo com maior prioridade
pcb_t *dequeue_priority(queue_t *rq) {

    queue_elem_t *current = rq->head;
    queue_elem_t *best = NULL;

    // Percorre a ready_queue
    while (current != NULL) {

        if (best == NULL || current->pcb->priority < best->pcb->priority) {
            best = current;
        }

        current = current->next;
    }

    // Verifica se a fila esta vazia
    if (best == NULL) {
        return NULL;
    }

    // Guarda o processo selecionado
    pcb_t *task = best->pcb;

    // Remove o elemento da fila
    remove_queue_elem(rq, best);
    free(best);

    return task;
}


// Devolve o quantum correspondente a prioridade
uint32_t get_mlfq_quantum(int priority) {

    switch (priority) {
        case 0:
            return MLFQ_QUANTUM_0;

        case 1:
            return MLFQ_QUANTUM_1;

        case 2:
            return MLFQ_QUANTUM_2;

        default:
            return MLFQ_QUANTUM_2;
    }
}


// MULTILEVEL FEEDBACK QUEUE
int sched_mlfq(uint32_t current_time_ms, queue_t *rq,
               queue_t *cq, pcb_t **cpu_task) {

    if (*cpu_task) {

        // Atualiza o tempo de execucao
        (*cpu_task)->ellapsed_time_ms += TICKS_MS;
        (*cpu_task)->quantum_used_ms += TICKS_MS;

        uint32_t quantum = get_mlfq_quantum((*cpu_task)->priority);

        // Verifica se o burst terminou
        if ((*cpu_task)->ellapsed_time_ms >= (*cpu_task)->time_ms) {

            printf("[MLFQ] PID %d | Burst terminado | Prioridade: %d | Executado: %u ms\n",
                   (*cpu_task)->pid,
                   (*cpu_task)->priority,
                   (*cpu_task)->ellapsed_time_ms);

            // Desce de prioridade se esgotou o quantum
            if ((*cpu_task)->quantum_used_ms >= quantum) {

                if ((*cpu_task)->priority < MLFQ_LEVELS - 1) {

                    int old_priority = (*cpu_task)->priority;

                    (*cpu_task)->priority++;

                    printf("[MLFQ] PID %d | Quantum esgotado no fim do burst | Prioridade: %d -> %d\n",
                        (*cpu_task)->pid,
                        old_priority,
                        (*cpu_task)->priority);
                }

                (*cpu_task)->quantum_used_ms = 0;
            }

            finish_burst(current_time_ms, cq, *cpu_task);
            *cpu_task = NULL;
        }

        // Verifica se o quantum terminou
        else if ((*cpu_task)->quantum_used_ms >= quantum) {

            int old_priority = (*cpu_task)->priority;

            // Desce de prioridade
            if ((*cpu_task)->priority < MLFQ_LEVELS - 1) {
                (*cpu_task)->priority++;
            }

            printf("[MLFQ] PID %d | Quantum terminado | Prioridade: %d -> %d | Executado: %u/%u ms\n",
                   (*cpu_task)->pid,
                   old_priority,
                   (*cpu_task)->priority,
                   (*cpu_task)->ellapsed_time_ms,
                   (*cpu_task)->time_ms);

            // Reinicia o quantum
            (*cpu_task)->quantum_used_ms = 0;

            // Recoloca o processo na ready_queue
            enqueue_pcb(rq, *cpu_task);
            *cpu_task = NULL;
        }

        // Verifica se existe um processo com maior prioridade
        else {

            queue_elem_t *current = rq->head;

            while (current != NULL) {

                if (current->pcb->priority < (*cpu_task)->priority) {

                    printf("[MLFQ] PID %d | Interrompido pelo PID %d de maior prioridade\n",
                           (*cpu_task)->pid,
                           current->pcb->pid);

                    enqueue_pcb(rq, *cpu_task);
                    *cpu_task = NULL;
                    break;
                }

                current = current->next;
            }
        }
    }

    // Seleciona o processo com maior prioridade
    if (*cpu_task == NULL) {

        *cpu_task = dequeue_priority(rq);

        if (*cpu_task) {

            (*cpu_task)->slice_start_ms = current_time_ms;

            printf("[MLFQ] PID %d | Entrou no CPU | Prioridade: %d | Quantum disponivel: %u ms | Restante: %u ms\n",
                   (*cpu_task)->pid,
                   (*cpu_task)->priority,
                   get_mlfq_quantum((*cpu_task)->priority)
                       - (*cpu_task)->quantum_used_ms,
                   (*cpu_task)->time_ms
                       - (*cpu_task)->ellapsed_time_ms);

            return 1;
        }
    }

    return 0;
}
int scheduler(uint32_t current_time_ms, queue_t *rq, queue_t *cq, pcb_t **cpu_task) {
    switch (sched_algo) {
        case SCHED_FIFO: return sched_fifo(current_time_ms, rq, cq, cpu_task);

        // SELECIONA ROUND ROBIN
        case SCHED_RR: return sched_rr(current_time_ms, rq, cq, cpu_task);

        // Seleciona o algoritmo MLFQ
        case SCHED_MLFQ: return sched_mlfq(current_time_ms, rq, cq, cpu_task);
    }
    return 0;
}
