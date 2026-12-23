// The bytecode twin of parameter-untyped-unbounded.sv.
// RUN: talos -O1 --execution-tier=bytecode %S/parameter-untyped-unbounded.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/parameter-untyped-unbounded.sv
