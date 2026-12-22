// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/virtual-clocking-input-wait.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/virtual-clocking-input-wait.sv
