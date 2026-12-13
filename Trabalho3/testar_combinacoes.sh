#!/bin/sh

for sched in FIFO RR MLFQ; do
    for vm in FIFO RANDOM LRU NRU CLOCK; do

        echo "========================================"
        echo "TESTE: $sched + $vm"
        echo "========================================"

        if sh run.sh --cores 2 \
            --sched "$sched" --vm "$vm" \
            --vpages 30 --pframes 4 --threshold 2 \
            --scen cenarios/integracao.csv \
            --scen cenarios/integracao.csv \
            --scen cenarios/integracao.csv
        then
            echo "[TESTE] $sched + $vm | Execucao concluida"
        else
            echo "[TESTE] $sched + $vm | ERRO"
        fi

    done
done