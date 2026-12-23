// RUN: talos -O1 --execution-tier=bytecode %S/event-string-character.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/event-string-character.sv
