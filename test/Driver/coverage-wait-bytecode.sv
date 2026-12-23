// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/coverage-wait.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/coverage-wait.sv
