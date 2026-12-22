// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/clocking-inout-net-same-process.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/clocking-inout-net-same-process.sv
