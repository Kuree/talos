// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/clocking-output-net-member.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/clocking-output-net-member.sv
