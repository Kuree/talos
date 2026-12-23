// RUN: talos -O1 --execution-tier=bytecode %S/pattern-format-signed-elements.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/pattern-format-signed-elements.sv
