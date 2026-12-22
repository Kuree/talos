// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/monitor-managed-arguments.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/monitor-managed-arguments.sv
