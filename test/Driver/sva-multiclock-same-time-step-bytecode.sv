// RUN: talos -O1 --execution-tier=bytecode %S/sva-multiclock-same-time-step.sv -o %t
// RUN: %t | FileCheck %S/sva-multiclock-same-time-step.sv

// The bytecode twin of sva-multiclock-same-time-step.sv (IEEE 1800-2023
// 16.13.1, 16.13.2).
