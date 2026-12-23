// RUN: talos -O1 --execution-tier=bytecode %S/randomize-container-other-handle.sv -o %t
// RUN: %t | FileCheck %S/randomize-container-other-handle.sv
