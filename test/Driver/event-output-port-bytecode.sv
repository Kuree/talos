// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/event-output-port.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/event-output-port.sv
