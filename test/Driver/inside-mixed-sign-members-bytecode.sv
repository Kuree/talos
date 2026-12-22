// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/inside-mixed-sign-members.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/inside-mixed-sign-members.sv
