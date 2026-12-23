// RUN: talos -O1 --execution-tier=bytecode %S/ferror-failed-open.sv -o %t
// RUN: %t | FileCheck %S/ferror-failed-open.sv
