// The bytecode twin of clocking-input-zero-skew-of-clocking-input.sv.
// RUN: talos -O1 --execution-tier=bytecode %S/clocking-input-zero-skew-of-clocking-input.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/clocking-input-zero-skew-of-clocking-input.sv
