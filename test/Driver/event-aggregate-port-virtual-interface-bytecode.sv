// RUN: talos -O1 --execution-tier=bytecode %S/event-aggregate-port-virtual-interface.sv -o %t
// RUN: %t | FileCheck %S/event-aggregate-port-virtual-interface.sv

// The bytecode twin of event-aggregate-port-virtual-interface.sv.
