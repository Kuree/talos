// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/wait-order-virtual-interface.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/wait-order-virtual-interface.sv
