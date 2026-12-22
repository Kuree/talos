// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/clocking-real-input.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/clocking-real-input.sv
