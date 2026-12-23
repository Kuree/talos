// RUN: talos -O1 --execution-tier=bytecode %S/implicit-event-local-container.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/implicit-event-local-container.sv
