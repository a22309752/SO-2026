#!/bin/sh

TOTAL=0
PASSED=0
FAILED=0

mkdir -p resultados_testes

testar() {
    nome="$1"
    apps="$2"
    acessos="$3"
    shift 3

    TOTAL=$((TOTAL + 1))

    resultado="resultados_testes/$nome.txt"

    sh run.sh "$@" > "$resultado" 2>&1
    status=$?

    log=$(sed -n 's/^ossim:.* ->  //p' "$resultado")
    concluidas=$(grep -c "terminou com codigo 0" "$resultado")
    stats=$(grep "stats:" "$resultado" | tail -1)

    if [ "$status" -eq 0 ] &&
       [ "$concluidas" -eq "$apps" ] &&
       echo "$stats" | grep -q "accesses=$acessos " &&
       grep -q "Todas as threads terminaram" "$log"
    then
        PASSED=$((PASSED + 1))
        echo "[PASS] $nome | $stats"
    else
        FAILED=$((FAILED + 1))
        echo "[FAIL] $nome | Consultar $resultado"
    fi
}

# 1. ESCALONAMENTO - 6 TESTES

for sched in FIFO RR MLFQ; do

    testar "escalonamento1_$sched" 3 18 \
        --cores 1 --sched "$sched" --vm FIFO \
        --vpages 30 --pframes 30 --threshold 2 \
        --scen cenarios/escalonamento1.csv \
        --scen cenarios/escalonamento1.csv \
        --scen cenarios/escalonamento1.csv

    testar "escalonamento2_$sched" 3 18 \
        --cores 1 --sched "$sched" --vm FIFO \
        --vpages 30 --pframes 30 --threshold 2 \
        --scen cenarios/cpu_bound.csv \
        --scen cenarios/cpu_bound.csv \
        --scen cenarios/io_bound.csv

done

# 2. MEMORIA - 15 TESTES

for cenario in memoria1 memoria2 memoria3; do

    acessos=5

    if [ "$cenario" = "memoria3" ]; then
        acessos=15
    fi

    for vm in FIFO RANDOM LRU NRU CLOCK; do

        testar "${cenario}_$vm" 1 "$acessos" \
            --cores 1 --sched FIFO --vm "$vm" \
            --vpages 30 --pframes 4 --threshold 2 \
            --scen "cenarios/$cenario.csv"

    done
done

# 3. INTEGRACAO - 15 TESTES

for sched in FIFO RR MLFQ; do
    for vm in FIFO RANDOM LRU NRU CLOCK; do

        testar "integracao_${sched}_$vm" 3 45 \
            --cores 2 --sched "$sched" --vm "$vm" \
            --vpages 30 --pframes 4 --threshold 2 \
            --scen cenarios/integracao.csv \
            --scen cenarios/integracao.csv \
            --scen cenarios/integracao.csv

    done
done

# 4. MULTICORE - 4 TESTES

for cores in 1 2 4 8; do

    testar "multicore_$cores" 8 120 \
        --cores "$cores" --sched FIFO --vm LRU \
        --vpages 30 --pframes 4 --threshold 2 \
        --scen cenarios/integracao.csv \
        --scen cenarios/integracao.csv \
        --scen cenarios/integracao.csv \
        --scen cenarios/integracao.csv \
        --scen cenarios/integracao.csv \
        --scen cenarios/integracao.csv \
        --scen cenarios/integracao.csv \
        --scen cenarios/integracao.csv

done

# RESULTADOS FINAIS

echo "========================================"
echo "RESULTADOS DOS TESTES DE REGRESSAO"
echo "========================================"
echo "Total: $TOTAL"
echo "Aprovados: $PASSED"
echo "Falhados: $FAILED"
echo "========================================"

[ "$FAILED" -eq 0 ]