// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// A function in a port expression runs in the selected interface even when
// its result contributes no bits to the read (11.3.5, 25.5.4).
interface Bus;
  bit [3:0] mask, data;
  int calls;
  function automatic bit [3:0] sample(bit [3:0] value);
    calls++;
    return mask ^ value;
  endfunction
  modport rd(input .p({sample(data), data}));
endinterface
module top;
  Bus i(), j();
  virtual Bus.rd v[2];
  int idx = 1;
  bit [7:0] value;
  initial begin
    v[0] = i;
    v[1] = j;
    i.mask = 8;
    i.data = 2;
    j.mask = 1;
    j.data = 6;
    #1 value = v[idx].p;
    $display("%h %0d %0d", value, i.calls, j.calls);
    #1 value = v[idx].p[3:0];
    $display("%h %0d %0d", value, i.calls, j.calls);
    idx = 0;
    #1 value = v[idx].p;
    $display("%h %0d %0d", value, i.calls, j.calls);
  end
endmodule

// CHECK: 76 0 1
// CHECK-NEXT: 06 0 2
// CHECK-NEXT: a2 1 2
