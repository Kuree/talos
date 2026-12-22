// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/random-guard-null-virtual-interface.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/random-guard-null-virtual-interface.sv
