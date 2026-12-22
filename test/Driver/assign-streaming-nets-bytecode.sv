// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/assign-streaming-nets.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/assign-streaming-nets.sv
