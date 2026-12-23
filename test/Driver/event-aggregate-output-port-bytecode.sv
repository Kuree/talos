// RUN: talos -O1 --execution-tier=bytecode %S/event-aggregate-output-port.sv -o %t
// RUN: %t | FileCheck %S/event-aggregate-output-port.sv

// The bytecode twin of event-aggregate-output-port.sv.
