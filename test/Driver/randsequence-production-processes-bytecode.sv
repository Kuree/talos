// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/randsequence-production-processes.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/randsequence-production-processes.sv
