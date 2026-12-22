// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/coverpoint-function-captures.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/coverpoint-function-captures.sv
