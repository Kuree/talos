// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/clocking-modport-part-select.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/clocking-modport-part-select.sv
