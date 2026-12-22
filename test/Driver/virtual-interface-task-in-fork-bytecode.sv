// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O0 %S/virtual-interface-task-in-fork.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/virtual-interface-task-in-fork.sv
