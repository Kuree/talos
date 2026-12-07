// RUN: talos --std=1800-2023 -O1 --vpi=off %s -o %t
// RUN: %t | FileCheck %s --match-full-lines
// RUN: talos --std=1800-2023 -O1 --vpi=off -emit-sim %s | FileCheck %s --check-prefix=HASH

// IEEE 1800-2023 7.12.1 (lrm-2023.txt:10903-10909) selects one entry for
// each distinct key and permits any of the indices for equal keys. The
// first occurrence is selected here. Preserve X/Z identity at integral
// leaves (11.4.5, lrm-2023.txt:17934-17942). Equal signed zeros share a
// key. Every NaN keeps its own result entry, even with an identical payload.
// CHECK: real=8 indices='{0, 2, 3, 4, 5, 7, 8, 9} zero=8000000000000000
// CHECK-NEXT: records=7 indices='{0, 2, 4, 5, 6, 7, 8}
// CHECK-NEXT: projection='{0, 6, 7}
// CHECK-NEXT: small=2 indices='{0, 2}
// HASH-DAG: simulation.array.unique_key {{.*}} : (f64)
// HASH-DAG: simulation.array.unique_key {{.*}} : (!simulation.unpacked_struct

module top;
  typedef logic [1:0] sample_t [2];
  typedef struct {
    byte kind;
    sample_t samples;
    real amount;
    string label_text;
  } record_t;

  real real_keys[$], real_found[$];
  record_t records[$], record_found[$];
  int indices[$];
  real negative_zero, nan_a, nan_b, infinity;
  record_t baseline;

  initial begin
    negative_zero = $bitstoreal(64'h8000000000000000);
    nan_a = $bitstoreal(64'h7ff8000000000001);
    nan_b = $bitstoreal(64'h7ff8000000000002);
    infinity = $bitstoreal(64'h7ff0000000000000);
    real_keys = '{negative_zero, 0.0, nan_a, nan_a, nan_b, 2.25, 2.25,
                  infinity, -infinity, 1.5, infinity, -infinity};
    real_found = real_keys.unique();
    indices = real_keys.unique_index();
    $display("real=%0d indices=%p zero=%016h", real_found.size(), indices,
             $realtobits(real_found[0]));

    baseline = '{7, '{2'bxz, 2'b01}, negative_zero, "abc"};
    records = '{baseline, '{7, '{2'bxz, 2'b01}, 0.0, "abc"},
                '{7, '{2'bzx, 2'b01}, 0.0, "abc"},
                '{7, '{2'bzx, 2'b01}, negative_zero, "abc"},
                '{7, '{2'bxz, 2'b10}, 0.0, "abc"},
                '{7, '{2'bxz, 2'b01}, 0.0, "abd"},
                '{7, '{2'bxz, 2'b01}, nan_a, "abc"},
                '{7, '{2'bxz, 2'b01}, nan_a, "abc"},
                '{8, '{2'bxz, 2'b01}, 0.0, "abc"},
                baseline, '{7, '{2'bxz, 2'b10}, 0.0, "abc"}};
    record_found = records.unique();
    indices = records.unique_index();
    $display("records=%0d indices=%p", record_found.size(), indices);
    indices = records.unique_index with (item.amount);
    $display("projection=%p", indices);

    records = '{baseline, '{7, '{2'bxz, 2'b01}, 0.0, "abc"},
                '{7, '{2'bzx, 2'b01}, 0.0, "abc"}};
    record_found = records.unique();
    indices = records.unique_index();
    $display("small=%0d indices=%p", record_found.size(), indices);
  end
endmodule
