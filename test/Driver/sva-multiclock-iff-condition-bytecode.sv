// RUN: talos -O1 --execution-tier=bytecode %S/sva-multiclock-iff-condition.sv -o %t
// RUN: %t | FileCheck %S/sva-multiclock-iff-condition.sv

// The bytecode twin of sva-multiclock-iff-condition.sv (IEEE 1800-2023 9.4.2.3,
// 14.13).
