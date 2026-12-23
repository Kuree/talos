// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/modport-packed-select.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/modport-packed-select.sv
