// RUN: talos -O1 --execution-tier=bytecode %S/event-aggregate-input-port-expression.sv -o %t
// RUN: %t | FileCheck %S/event-aggregate-input-port-expression.sv

// The bytecode twin of event-aggregate-input-port-expression.sv.
