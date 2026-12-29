// RUN: talos -O0 %s -o %t.o0 && %t.o0 > %t.o0.out 2> %t.o0.err && FileCheck %s < %t.o0.out && FileCheck %s --check-prefix=WARN --implicit-check-not='warning:' < %t.o0.err
// RUN: talos -O3 %s -o %t.o3 && %t.o3 > %t.o3.out 2> %t.o3.err && FileCheck %s < %t.o3.out && FileCheck %s --check-prefix=WARN --implicit-check-not='warning:' < %t.o3.err
// RUN: talos --two-state %s -o %t.2s && %t.2s > %t.2s.out 2> %t.2s.err && FileCheck %s < %t.2s.out && FileCheck %s --check-prefix=WARN --implicit-check-not='warning:' < %t.2s.err
// RUN: talos --vpi=read %s -o %t.vr && %t.vr > %t.vr.out 2> %t.vr.err && FileCheck %s < %t.vr.out && FileCheck %s --check-prefix=WARN --implicit-check-not='warning:' < %t.vr.err
// RUN: talos --vpi=full %s -o %t.vf && %t.vf > %t.vf.out 2> %t.vf.err && FileCheck %s < %t.vf.out && FileCheck %s --check-prefix=WARN --implicit-check-not='warning:' < %t.vf.err
// RUN: talos --native-scheduler=generic %s -o %t.gen && %t.gen > %t.gen.out 2> %t.gen.err && FileCheck %s < %t.gen.out && FileCheck %s --check-prefix=WARN --implicit-check-not='warning:' < %t.gen.err
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc > %t.bc.out 2> %t.bc.err && FileCheck %s < %t.bc.out && FileCheck %s --check-prefix=WARN --implicit-check-not='warning:' < %t.bc.err

// IEEE 1800-2023 7.8.6, 7.8.7, 7.9.11: reading a nonexistent associative array
// entry issues a warning and returns the default value unless a user-specified
// default is set. Reading existing keys, allocating writes (++, member write,
// ref actuals), exists(), delete(), and unique() issue no warning. Nor does a
// constraint whose guard is false (18.5.12); one without a guard does, and so
// does the guard itself.

module top;
  typedef struct { int x; int y; } xy_t;

  class Guarded;
    int entries[int];
    bit use_entry;
    rand int value;
    constraint c {
      if (use_entry) value == entries[99];
      else value == 9;
    }
  endclass

  class Evaluated;
    int entries[int];
    rand int value;
    constraint c { value == entries[99]; }
  endclass

  class Guard;
    int entries[int];
    rand int value;
    constraint c {
      if (entries[99] != 0) value == 2;
      else value == 8;
    }
  endclass

  bit empty_bits[int];
  int map[int];
  int with_default[int] = '{default: 7};
  int zero_default[int] = '{default: 0};
  int by_string[string];
  xy_t structs[int];

  function automatic void bump(ref int target);
    target = target + 3;
  endfunction

  initial begin
    automatic logic [3:0] arr[4] = '{4'd1, 4'd2, 4'd1, 4'd3};
    automatic logic [3:0] uniq[$];

    // Missing reads without a user default warn, also the last two, of a
    // constraint and of a guard (5 warnings total).
    $display("empty %b", empty_bits[3]);
    map[10] = 42;
    map.delete(10);
    $display("deleted %0d", map[10]);
    $display("str %0d", by_string["missing"]);

    // Existing key, user-specified defaults, allocating writes, ref actual,
    // exists/delete, and unique() emit no warnings.
    map[2] = 99;
    map[5]++;
    structs[1].x = 8;
    bump(map[7]);
    uniq = arr.unique();
    $display("ok %0d %0d %0d %0d %0d %0d %0d %0d",
             map[2], map[5], structs[1].x, structs[1].y,
             map[7], with_default[9], zero_default[9], uniq.size());
    if (map.exists(99))
      $fatal(1, "unexpected key");
    map.delete(99);
    begin
      automatic Guarded guarded = new;
      automatic Evaluated evaluated = new;
      automatic Guard guard = new;
      void'(guarded.randomize());
      $display("guarded %0d", guarded.value);
      void'(evaluated.randomize());
      $display("evaluated %0d", evaluated.value);
      void'(guard.randomize());
      $display("guard %0d", guard.value);
    end
  end
endmodule

// CHECK: empty 0
// CHECK-NEXT: deleted 0
// CHECK-NEXT: str 0
// CHECK-NEXT: ok 99 1 8 0 3 7 0 3
// CHECK-NEXT: guarded 9
// CHECK-NEXT: evaluated 0
// CHECK-NEXT: guard 8

// WARN: warning: {{.*}}associative-missing-key-warning.sv:61: reading nonexistent associative array entry
// WARN-NEXT: warning: {{.*}}associative-missing-key-warning.sv:64: reading nonexistent associative array entry
// WARN-NEXT: warning: {{.*}}associative-missing-key-warning.sv:65: reading nonexistent associative array entry
// WARN-NEXT: warning: {{.*}}associative-missing-key-warning.sv:32: reading nonexistent associative array entry
// WARN-NEXT: warning: {{.*}}associative-missing-key-warning.sv:39: reading nonexistent associative array entry
