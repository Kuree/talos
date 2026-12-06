// RUN: talos --std=1800-2023 -O1 -I %S/Inputs --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %S/Inputs/assoc-endpoint-mutations.svh

`include "assoc-endpoint-mutations.svh"
