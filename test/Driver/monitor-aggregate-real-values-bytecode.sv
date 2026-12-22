// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/monitor-aggregate-real-values.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/monitor-aggregate-real-values.sv
