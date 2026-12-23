// RUN: talos -O1 --execution-tier=bytecode %S/output-argument-not-stored.sv -o %t.exe
// RUN: %t.exe +yes=5a | FileCheck %S/output-argument-not-stored.sv
