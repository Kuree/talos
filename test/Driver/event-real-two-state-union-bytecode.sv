// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/event-real-two-state-union.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/event-real-two-state-union.sv
