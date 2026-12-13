#!/bin/sh

for cores in 1 2 4 8; do

    echo "================================"
    echo "TESTE COM $cores CORES"
    echo "================================"

    sh run.sh --cores "$cores" \
        --sched FIFO --vm LRU \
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