// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/set-array-members.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/set-array-members.sv
