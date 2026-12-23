// The bytecode twin of streaming-unpack-nested.sv.
// RUN: talos -O1 --execution-tier=bytecode %S/streaming-unpack-nested.sv -o %t
// RUN: %t | FileCheck %S/streaming-unpack-nested.sv
