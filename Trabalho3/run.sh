#!/bin/sh

# Corre o ossim e a(s) application, cada um com o output para um .log.
#
#   ./run.sh [argumentos do ossim] --scen ficheiro.csv [--scen ficheiro2.csv ...]
#
# Todos os argumentos que nao sao --scen sao passados ao ossim.
# Cria ossim-<datetime>.log e basic-<datetime>.log na pasta atual.
# BUILD_DIR indica onde estao os binarios.

usage() {
    cat <<USAGE
Uso: $0 [argumentos do ossim] --scen ficheiro.csv [--scen ficheiro2.csv ...]

Arranca o ossim, corre uma application por cada --scen (em simultaneo), termina o
ossim no fim e guarda o output em:
  ossim-<data-hora>.log   output do simulador
  basic-<data-hora>.log   output da(s) aplicacao(oes)

Opcoes:
  --scen FICHEIRO     perfil .csv de uma aplicacao
  --vpages N          paginas virtuais por processo (omissao: 16)
  --pframes N         frames fisicas (omissao: 10)
  --threshold N      frames livres minimas (omissao: 3)
  --vm ALGO          FIFO | RANDOM | LRU | NRU | CLOCK
  --sched ALGO       FIFO | RR | MLFQ
  --cores N          numero de cores (omissao: 1)
  -h, --help         mostra esta ajuda

Qualquer outro argumento e passado tal e qual ao ossim.
Variavel BUILD_DIR: pasta dos binarios.

Exemplos:
  $0 --cores 2 --sched FIFO --vm LRU --scen cenarios/basico.csv
  $0 --cores 2 --sched RR --vm CLOCK --scen cenarios/basico.csv
USAGE
}

[ $# -eq 0 ] && { usage; exit 0; }

# Separa os cenarios dos restantes argumentos
SCENS=""
n=$#

while [ $n -gt 0 ]; do

    a="$1"
    shift
    n=$((n - 1))

    case "$a" in

        -h|--help)
            usage
            exit 0
            ;;

        --scen)
            [ $n -gt 0 ] || {
                echo "Erro: --scen precisa de um ficheiro." >&2
                usage >&2
                exit 1
            }

            SCENS="$SCENS $1"
            shift
            n=$((n - 1))
            ;;

        *)
            set -- "$@" "$a"
            ;;

    esac
done

# Verifica os ficheiros de input
[ -n "$SCENS" ] || {
    echo "Erro: indique pelo menos um --scen ficheiro.csv." >&2
    usage >&2
    exit 1
}

for f in $SCENS; do

    [ -f "$f" ] || {
        echo "Erro: ficheiro nao encontrado: $f" >&2
        exit 1
    }

done

# Procura os executaveis
if [ -z "$BUILD_DIR" ]; then

    for d in build cmake-build-debug; do

        [ -x "$d/ossim" ] &&
        [ -x "$d/application" ] &&
        BUILD_DIR="$d" &&
        break

    done

fi

if [ -z "$BUILD_DIR" ] ||
   [ ! -x "$BUILD_DIR/ossim" ] ||
   [ ! -x "$BUILD_DIR/application" ]; then

    echo "Nao encontrei ossim e application compilados." >&2
    echo "Compile os dois alvos primeiro." >&2

    exit 1
fi

# Cria os nomes dos ficheiros de logs
STAMP=$(date +%Y%m%d-%H%M%S)

OSSIM_LOG="ossim-$STAMP.log"
APP_LOG="basic-$STAMP.log"

# Inicia o simulador
"$BUILD_DIR/ossim" "$@" > "$OSSIM_LOG" 2>&1 &

OSSIM_PID=$!

# Espera que o simulador crie o socket
i=0

while [ ! -S /tmp/scheduler.sock ]; do

    if ! kill -0 "$OSSIM_PID" 2>/dev/null; then

        echo "O ossim terminou ao arrancar; ver $OSSIM_LOG" >&2
        cat "$OSSIM_LOG" >&2

        exit 1
    fi

    i=$((i + 1))

    [ $i -gt 50 ] && {
        echo "Timeout a esperar pelo ossim" >&2
        kill "$OSSIM_PID"
        exit 1
    }

    sleep 0.1

done

echo "ossim:       $BUILD_DIR/ossim $*  ->  $OSSIM_LOG"
echo "application:$SCENS  ->  $APP_LOG"

# Guarda os PIDs das aplicacoes
APP_PIDS=""
FAILED=0

# Inicia todas as aplicacoes em simultaneo
for f in $SCENS; do

    "$BUILD_DIR/application" "$f" >> "$APP_LOG" 2>&1 &

    APP_PID=$!

    APP_PIDS="$APP_PIDS $APP_PID"

    echo "[RUN] Aplicacao $APP_PID iniciada | Cenario: $f"

done

# Espera que todas as aplicacoes terminem
for pid in $APP_PIDS; do

    wait "$pid"

    status=$?

    echo "[RUN] Aplicacao $pid terminou com codigo $status"

    if [ "$status" -ne 0 ]; then
        FAILED=1
    fi

done

# Termina o simulador depois das aplicacoes
sleep 1

kill -INT "$OSSIM_PID" 2>/dev/null

wait "$OSSIM_PID"

if [ "$?" -ne 0 ]; then
    FAILED=1
fi

echo "Concluido."

# Apresenta as estatisticas
grep -a "stats" "$OSSIM_LOG"

exit "$FAILED"