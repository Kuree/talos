// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/net-array-runtime-delay.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/net-array-runtime-delay.sv
