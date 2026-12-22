// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --vpi=full --execution-tier=bytecode -O1 %S/vpi-event-formal.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/vpi-event-formal.sv
