// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/set-narrowed-constant.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/set-narrowed-constant.sv
