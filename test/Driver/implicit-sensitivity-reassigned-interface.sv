// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// A process with implicit sensitivity waits for the member of each interface
// instance that it read, also where it has assigned the virtual interface again
// since (IEEE 1800-2023 9.2.2.2.1, 9.4.2.2, 25.9).

interface bus;
  logic [3:0] a = 0;
endinterface

module top;
  bus b0(), b1();
  virtual bus both[2], shared, wild;
  int local_handle, loop, module_handle, null_handle, returned, implicit;

  function automatic virtual bus pick(int i);
    if (i) return b1;
    return b0;
  endfunction

  always_comb begin
    automatic virtual bus v = b0;
    local_handle = v.a;
    v = b1;
    local_handle += 100 * v.a;
  end
  always_comb begin
    loop = 0;
    for (int i = 0; i < 2; i++) begin
      automatic virtual bus v = both[i];
      if (v != null) loop += v.a * (i ? 100 : 1);
    end
  end
  always_comb begin
    shared = b0;
    module_handle = shared.a;
    shared = b1;
    module_handle += 100 * shared.a;
  end
  always_comb begin
    automatic virtual bus v = b0;
    null_handle = v.a;
    v = null;
  end
  always_comb begin
    automatic virtual bus v = pick(0);
    returned = v.a;
    v = pick(1);
    returned += 100 * v.a;
  end
  always @* begin
    wild = b0;
    implicit = wild.a;
    wild = b1;
    implicit += 100 * wild.a;
  end

  task show;
    #1 $display("%0d %0d %0d %0d %0d %0d", local_handle, loop, module_handle,
                null_handle, returned, implicit);
  endtask

  initial begin
    both = '{b0, b1};
    // CHECK: 0 0 0 0 0
    show();
    // CHECK-NEXT: 1 1 1 1 1 1
    b0.a = 1;
    show();
    // CHECK-NEXT: 201 201 201 1 201 201
    b1.a = 2;
    show();
    // CHECK-NEXT: 203 203 203 3 203 203
    b0.a = 3;
    show();
    $finish(0);
  end
endmodule
