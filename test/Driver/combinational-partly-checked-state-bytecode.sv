// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/combinational-partly-checked-state.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/combinational-partly-checked-state.sv
