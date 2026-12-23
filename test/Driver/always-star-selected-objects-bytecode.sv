// RUN: talos -O1 --execution-tier=bytecode %S/always-star-selected-objects.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/always-star-selected-objects.sv
