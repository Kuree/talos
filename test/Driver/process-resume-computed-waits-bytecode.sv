// RUN: talos -O1 --execution-tier=bytecode --vpi=off --timescale=1ns/1ns %S/process-resume-computed-waits.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/process-resume-computed-waits.sv
