// RUN: talos -O1 --execution-tier=bytecode %S/initial-labelled-assertion.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/initial-labelled-assertion.sv
