// RUN: talos --std=1800-2023 -O1 %s -o %t
// RUN: env TALOS_RT_GC_THRESHOLD=1 %t | FileCheck %s

// IEEE 1800-2023 7.12.2 (LRM lines 10969–10976) orders queue entries by
// the with-clause key in ascending and descending order.
module top;
  typedef struct packed {
    int key;
    int id;
  } entry_t;
  entry_t entries[$];
  logic [3:0] mixed[$] = '{4'd8, 4'd3, 4'bxx01, 4'd7,
                          4'd1, 4'bz001, 4'd6, 4'd2};

  entry_t odd[$];
  real real_values[$] = '{16.0, 15.0, 14.0, 13.0, 12.0, 11.0, 10.0, 9.0,
                          $bitstoreal(64'h7ff8000000000001),
                          8.0, 7.0, 6.0, 5.0, 4.0, 3.0, 2.0, 1.0};
  int fixed_values[4] = '{4, 1, 3, 2};
  int dynamic_values[] = '{5, 3, 4, 1, 2};
  string names[$];

  task automatic show_ids(string label);
    $write("%s=", label);
    foreach (odd[i])
      $write("%0d%s", odd[i].id, i + 1 == odd.size() ? "\n" : ",");
  endtask

  task automatic sort_while_holding(ref string held);
    names.sort();
    if (held != "q managed payload")
      $fatal(1, "queue reference lost its element");
    held = "held managed payload";
  endtask

  initial begin
    entries = '{'{2, 20}, '{-1, 10}, '{2, 21}, '{0, 11}, '{-1, 12}};
    entries.sort() with (item.key);
    $display("ascending=%0d,%0d,%0d,%0d,%0d",
             entries[0].id, entries[1].id, entries[2].id,
             entries[3].id, entries[4].id);
    entries.rsort() with (item.key);
    $display("descending=%0d,%0d,%0d,%0d,%0d",
             entries[0].id, entries[1].id, entries[2].id,
             entries[3].id, entries[4].id);
    mixed.sort();
    $display("runs=%b,%b,%b,%b,%b,%b,%b,%b",
             mixed[0], mixed[1], mixed[2], mixed[3],
             mixed[4], mixed[5], mixed[6], mixed[7]);
    for (int i = 16; i >= 0; --i) begin
      automatic entry_t entry = '{i % 4, i};
      odd.push_back(entry);
      names.push_back($sformatf("%c managed payload", "a" + i));
    end
    odd.sort() with (item.key);
    show_ids("odd");
    odd.sort() with (item.key);
    show_ids("already-sorted");
    odd.rsort() with (item.key);
    show_ids("reverse");
    odd.sort() with (item.key);
    show_ids("from-reverse");

    real_values.sort();
    $display("real=%.0f,%.0f,%016h,%.0f,%.0f",
             real_values[0], real_values[7], $realtobits(real_values[8]),
             real_values[9], real_values[16]);
    fixed_values.sort();
    dynamic_values.sort();
    $display("fixed=%p dynamic=%p", fixed_values, dynamic_values);
    sort_while_holding(names[0]);
    $display("strings=%s|%s|%s", names[0], names[8], names[16]);
    $finish;
  end
endmodule

// CHECK: ascending=10,12,11,20,21
// CHECK-NEXT: descending=20,21,11,10,12
// CHECK-NEXT: runs=0011,1000,xx01,0001,0111,z001,0010,0110
// CHECK-NEXT: odd=16,12,8,4,0,13,9,5,1,14,10,6,2,15,11,7,3
// CHECK-NEXT: already-sorted=16,12,8,4,0,13,9,5,1,14,10,6,2,15,11,7,3
// CHECK-NEXT: reverse=15,11,7,3,14,10,6,2,13,9,5,1,16,12,8,4,0
// CHECK-NEXT: from-reverse=16,12,8,4,0,13,9,5,1,14,10,6,2,15,11,7,3
// CHECK-NEXT: real=9,16,7ff8000000000001,1,8
// CHECK-NEXT: fixed='{1, 2, 3, 4} dynamic='{1, 2, 3, 4, 5}
// CHECK-NEXT: strings=a managed payload|i managed payload|held managed payload
