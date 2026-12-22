// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/clocking-block-event-iff-sample.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/clocking-block-event-iff-sample.sv --implicit-check-not=gated --implicit-check-not=list
