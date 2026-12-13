Simulador Concorrente de Sistemas Operativos
Sistemas Operativos · Trabalho Prático 3 · 2026/2027

Este projeto estende o simulador de escalonamento e memória virtual fornecido na unidade curricular, acrescentando suporte a múltiplos cores, execução concorrente através de threads e mecanismos de sincronização. O simulador permite executar várias aplicações simultaneamente e combinar diferentes algoritmos de escalonamento do CPU e de substituição de páginas.

Autor(es): Guilherme Quartin Coelho a22309752, Afonso Quartau a22304676

Repositório: a22309752/SO-2026
Algoritmos
Escalonamento do CPU
O algoritmo de escalonamento é selecionado através do argumento --sched:
Algoritmo	Funcionamento
FIFO	Executa os processos pela ordem de chegada à fila de prontos, sem preempção durante o burst.
RR	Executa cada processo durante um quantum de 500 ms de CPU simulado. Se o burst não terminar, o processo regressa ao final da fila.
MLFQ	Utiliza três níveis de prioridade, com quantums de 100, 200 e 400 ms. Os processos descem de prioridade ao esgotar o quantum e podem ser interrompidos por processos de prioridade superior. O priority boost repõe as prioridades a cada 5000 ms, quando verificado pelo command worker.


Substituição de páginas
O algoritmo de substituição é selecionado através do argumento --vm:
Algoritmo	Critério de substituição
FIFO	Substitui a página carregada há mais tempo; implementação fornecida como ponto de partida.
RANDOM	Seleciona pseudoaleatoriamente uma das frames candidatas.
LRU	Substitui a página menos recentemente acedida, mantendo a ordem dos acessos através da estrutura de substituição.
NRU	Dá preferência às páginas com use_bit igual a zero. Os bits são limpos quando decorrem pelo menos 200 ms e é efetuada uma nova chamada a page_eviction().
CLOCK	Percorre circularmente os candidatos e concede uma segunda oportunidade às páginas cujo use_bit está ativo.


Os dois tipos de algoritmos são selecionados independentemente e permitem um total de 15 combinações. Cada execução utiliza um algoritmo de escalonamento comum a todos os cores e uma política de substituição comum à memória física partilhada.
Arquitetura concorrente
O número de cores simulados é definido através de --cores. Para N cores são criadas N + 2 threads de trabalho, além da thread principal (main).
Thread	Responsabilidade
core_worker	Uma thread por core. Retira processos da ready_queue, executa o escalonador e trata os pedidos de memória no início de cada burst.
command_worker	Recebe os comandos das aplicações, encaminha os processos para as filas apropriadas e verifica o priority boost do MLFQ.
block_worker	Atualiza os tempos de bloqueio e encaminha os processos cujas operações de E/S terminaram para a command_queue.
main	Inicializa os recursos partilhados, cria as threads com pthread_create(), aguarda um sinal de encerramento e espera pela conclusão das threads com pthread_join().


Cada core possui uma posição própria no array cpu_tasks. As filas de processos, a tabela de frames e o swap são partilhados. Um processo pode ser executado por cores diferentes ao longo dos seus bursts.
Sincronização
A exclusão mútua é garantida por um mutex global, state_lock, que protege os acessos às estruturas partilhadas e ao estado de execução. Esta opção simplifica a consistência das operações que envolvem várias estruturas e evita a necessidade de gerir uma ordem de aquisição de vários locks. Em contrapartida, serializa as secções críticas.

A variável de condição ready_cond permite que os cores sem trabalho aguardem pela chegada de processos à fila de prontos. A condição é verificada num ciclo while, com o mutex adquirido. pthread_cond_wait() liberta o mutex durante a espera e volta a adquiri-lo antes de regressar. pthread_cond_broadcast() notifica os cores quando chegam novos processos e durante o encerramento do simulador.
Estrutura do projeto
Ficheiro/pasta	Função
ossim.c	Parâmetros de execução, arquitetura multicore, criação das threads e sincronização.
application.c, burst_queue.c	Aplicação cliente e leitura dos bursts definidos nos cenários CSV.
scheduler.c, scheduler.h	Algoritmos de escalonamento e configuração dos quantums.
virtmem.c, virtmem.h, virtmem_types.h	Gestão de páginas, frames, swap e algoritmos de substituição.
queue.c, queue.h	Gestão das filas, comunicação com as aplicações e tratamento de bloqueios.
pcb.h	Estrutura do PCB, incluindo prioridade e tempo de quantum utilizado.
run.sh	Execução simultânea das aplicações, encerramento do simulador e registo em logs.
cenarios/	Cenários CSV utilizados nos testes.
testar_combinacoes.sh	Execução das 15 combinações de algoritmos com múltiplos cores.
testar_cores.sh	Comparação de execuções com 1, 2, 4 e 8 cores.
testar_regressao.sh	Execução e verificação automática dos 40 testes funcionais.
CMakeLists.txt	Configuração da compilação e do arquivo de entrega.


Compilação
O projeto utiliza C11, CMake 3.25 ou superior e POSIX Threads (pthread). Pode ser compilado num ambiente Linux, incluindo GitHub Codespaces.

A partir da raiz do repositório:
cd Trabalho3
cmake -S . -B build
cmake --build build
São gerados os executáveis build/ossim e build/application. Os comandos seguintes devem ser executados dentro da pasta Trabalho3.
Como executar
Exemplo de execução com dois cores, escalonamento RR, substituição LRU e três aplicações simultâneas:
sh run.sh --cores 2 --sched RR --vm LRU \
    --vpages 30 --pframes 4 --threshold 2 \
    --scen cenarios/integracao.csv \
    --scen cenarios/integracao.csv \
    --scen cenarios/integracao.csv
Parâmetro	Significado
--cores N	Número de cores simulados (omissão: 1).
--sched ALGORITMO	Escalonamento: FIFO, RR ou MLFQ (omissão: FIFO).
--vm ALGORITMO	Substituição: FIFO, RANDOM, LRU, NRU ou CLOCK (omissão: FIFO).
--vpages N	Número de páginas virtuais por processo (omissão: 16).
--pframes N	Número de frames físicas partilhadas (omissão: 10).
--threshold N	Número mínimo de frames livres procurado antes de cada pedido de página; deve estar entre 1 e o número de frames físicas (omissão: 3).
--scen ficheiro.csv	Cenário de uma aplicação. Repetir este argumento para executar várias aplicações.


O script aguarda pela conclusão de todas as aplicações e termina automaticamente o simulador. Cria os ficheiros ossim-*.log e basic-*.log.

Para observar o escalonamento, as substituições e as estatísticas da execução mais recente:
log=$(ls -t ossim-*.log | head -1)
grep -E 'PID:|\[RR\]|\[MLFQ\]|EVICTION|stats:' "$log"
Para observar a criação e o encerramento das threads e as notificações dos cores:
grep -E 'WORKER|Ready queue vazia|Acordou|\[MAIN\]' "$log"
Para consultar os tempos de conclusão das aplicações:
grep 'finished at time' "basic-${log#ossim-}"
Cenários de teste
Cada linha de um cenário indica o tempo de CPU, o tempo de bloqueio, a prioridade indicada no input e os pedidos de páginas. Por exemplo:
300,50,0,[1,-2,1,3,4]
O valor 1 representa uma leitura da página 1 e -2 uma escrita na página 2.
Cenário	Objetivo
escalonamento1.csv	Comparar FIFO, RR e MLFQ com três aplicações e bursts longos.
cpu_bound.csv	Representar uma aplicação intensiva em CPU, com bursts de 2000 ms.
io_bound.csv	Representar uma aplicação intensiva em E/S, com bursts de 50 ms e bloqueios de 200 ms.
memoria1.csv	Comparar as decisões de substituição perante a sequência 1 → 2 → 1 → 3 → 4.
memoria2.csv	Evidenciar o reset dos bits de referência do NRU entre bursts.
memoria3.csv	Comparar faltas de página e operações de swap perante 15 acessos, incluindo leituras e escritas.
integracao.csv	Combinar bursts longos, preempção, substituições e execução simultânea de várias aplicações.
validacao_memoria.csv	Verificar a libertação das frames e da página virtual 0 do swap.


Escalonamento
Para comparar aplicações CPU-bound e I/O-bound, mantendo o algoritmo de memória e os parâmetros fixos:
sh run.sh --cores 1 --sched MLFQ --vm FIFO \
    --vpages 30 --pframes 30 --threshold 2 \
    --scen cenarios/cpu_bound.csv \
    --scen cenarios/cpu_bound.csv \
    --scen cenarios/io_bound.csv
Repetir com --sched FIFO e --sched RR.
Substituição de páginas
Para observar a diferença entre FIFO e LRU, executar o cenário memoria1.csv com ambos os algoritmos:
sh run.sh --cores 1 --sched FIFO --vm LRU \
    --vpages 30 --pframes 4 --threshold 2 \
    --scen cenarios/memoria1.csv
Nos testes específicos, FIFO expulsou a página 1 por ter sido a primeira a entrar na memória, enquanto LRU expulsou a página 2 por não ter sido acedida novamente. No cenário memoria2.csv, o NRU escolheu a página 2 após a limpeza dos bits de referência.
Scripts de teste
sh testar_combinacoes.sh
sh testar_cores.sh
sh testar_regressao.sh
O script de regressão guarda os resultados individuais em resultados_testes/ e verifica o código de saída, o número de aplicações concluídas, os acessos à memória e a mensagem de encerramento das threads.
Resultados experimentais
Testes de regressão
A versão final do simulador obteve os seguintes resultados após as correções efetuadas durante a revisão do código:
Categoria	Testes aprovados
Escalonamento	6/6
Substituição de páginas	15/15
Integração de algoritmos	15/15
Configurações multicore	4/4
Total	40/40


Substituição de páginas
Resultados da versão final para memoria3.csv, com uma aplicação, um core, FIFO como escalonador, 30 páginas virtuais, quatro frames físicas e threshold igual a dois:
Algoritmo	Acessos	Page faults	Swap-in	Swap-out	Taxa de faults
FIFO	15	13	8	4	86,7%
RANDOM	15	11	6	4	73,3%
LRU	15	12	7	4	80,0%
NRU	15	13	8	4	86,7%
CLOCK	15	13	8	4	86,7%


Os resultados correspondem a uma execução de cada algoritmo. RANDOM pode apresentar valores diferentes noutras execuções.
Integração de algoritmos
Número de page faults obtido na versão final com dois cores e três aplicações do cenário integracao.csv (45 acessos em cada execução):
Escalonador / VM	FIFO	RANDOM	LRU	NRU	CLOCK
FIFO	39	38	36	39	39
RR	39	40	36	39	39
MLFQ	39	37	36	39	39


Todas as combinações concluíram as três aplicações com sucesso. Os 45 acessos registados em cada teste são consistentes com a realização dos pedidos de memória uma única vez por burst.
Execução multicore
Foram executadas oito aplicações do cenário integracao.csv com FIFO e LRU, variando o número de cores. As medições temporais abaixo foram obtidas antes das correções finais; os testes de regressão posteriores confirmaram a conclusão das aplicações e as mesmas estatísticas de memória, mas não voltaram a medir os tempos nesta tabela.
Cores	Aplicações concluídas (versão final)	Acessos (versão final)	Page faults (versão final)	Tempo total (medição inicial)	Speedup (medição inicial)
1	8/8	120	96	16,178 s	1,00×
2	8/8	120	96	8,132 s	1,99×
4	8/8	120	96	4,083 s	3,96×
8	8/8	120	96	2,133 s	7,58×


O tempo total corresponde ao intervalo entre o início da primeira aplicação e a conclusão da última. Os resultados mostram a redução do tempo de execução à medida que aumenta o número de cores simulados. Não representam uma medição direta da escalabilidade dos cores físicos do computador.
Interpretação
Os testes permitiram observar decisões de escalonamento, substituições de páginas, distribuição e migração de processos entre cores, espera por processos e encerramento das threads. Os resultados demonstram o funcionamento do simulador nos cenários executados, mas não constituem uma prova formal de ausência de condições de corrida ou deadlocks.

O desempenho dos algoritmos depende do padrão de acessos e da carga das aplicações. O menor número de faltas de página observado no RANDOM em determinados testes não implica que este seja universalmente superior aos restantes algoritmos.
Preparação da entrega
O projeto inclui um alvo CMake para gerar o arquivo de entrega. Colocar o relatório PDF na pasta Trabalho3 e executar:
cmake -S . -B build
cmake --build build --target archive
unzip -l build/entrega.zip
Confirmar que o ZIP contém o código-fonte, os cabeçalhos, o CMakeLists.txt, os scripts, os ficheiros de cenarios/, este README e o relatório. A entrega é efetuada no Moodle e o código deve estar disponível no repositório GitHub identificado acima.
