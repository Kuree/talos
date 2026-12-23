// RUN: talos -O0 --execution-tier=bytecode %S/sva-holds-strongly.sv -o %t
// RUN: %t | FileCheck %S/sva-holds-strongly.sv
