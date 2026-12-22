// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/clocking-edge-skew-bit-select.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/clocking-edge-skew-bit-select.sv
