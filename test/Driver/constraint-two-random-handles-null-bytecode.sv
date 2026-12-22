// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/constraint-two-random-handles-null.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/constraint-two-random-handles-null.sv
