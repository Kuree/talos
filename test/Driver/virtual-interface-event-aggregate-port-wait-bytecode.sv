// The bytecode twin of virtual-interface-event-aggregate-port-wait.sv.
// RUN: talos -O1 --execution-tier=bytecode %S/virtual-interface-event-aggregate-port-wait.sv -o %t
// RUN: %t | FileCheck %S/virtual-interface-event-aggregate-port-wait.sv
