// RUN: talos -O1 --execution-tier=bytecode %S/randomize-listed-handle.sv -o %t
// RUN: %t | FileCheck %S/randomize-listed-handle.sv
