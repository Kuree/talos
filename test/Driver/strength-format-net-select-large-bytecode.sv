// The bytecode twin of strength-format-net-select-large.sv.
// RUN: talos -O1 --execution-tier=bytecode %S/strength-format-net-select-large.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/strength-format-net-select-large.sv
