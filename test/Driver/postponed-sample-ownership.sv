// RUN: talos -O3 %s -o %t
// RUN: not %t 2>&1 | FileCheck %s --implicit-check-not=tick
// RUN: talos -O3 --execution-tier=bytecode %s -o %t
// RUN: not %t 2>&1 | FileCheck %s --implicit-check-not=tick

// The block event invokes the sampler synchronously. Even in the same
// time slot it cannot take a key made by another report (4.4.2.9).
// CHECK: error: {{.*}}changes a semaphore of the design
module top;
  function automatic int tick();
    return 7;
  endfunction
  covergroup G(input semaphore key) @@(begin tick);
    coverpoint key.try_get(1);
  endgroup
  function automatic int arm();
    semaphore key = new(1);
    G g = new(key);
    return 8;
  endfunction
  initial begin
    $strobe("arm %0d", arm());
    $strobe("tick %0d", tick());
  end
endmodule
