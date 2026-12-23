// RUN: talos -O1 --execution-tier=bytecode %S/clocking-block-event-resume.sv -o %t
// RUN: %t | FileCheck %S/clocking-block-event-resume.sv

// The bytecode twin of clocking-block-event-resume.sv.
