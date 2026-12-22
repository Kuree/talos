// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/random-object-receiver-alias.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/random-object-receiver-alias.sv
