// RUN: talos -O3 %s -o %t && %t | FileCheck --implicit-check-not=xyz %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck --implicit-check-not=xyz %s

// IEEE 1800-2023 21.2.3: a change of an argument's value displays the list,
// also when its text stays the same, however many members another argument has.
module top;
  typedef struct {
    int first[40];
    bit b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11;
    bit b12, b13, b14, b15, b16, b17, b18, b19, b20, b21, b22, b23;
    bit b24, b25, b26, b27, b28, b29, b30, b31, b32, b33, b34, b35;
    bit b36, b37, b38, b39, b40, b41, b42, b43, b44, b45, b46, b47;
    bit b48, b49, b50, b51, b52, b53, b54, b55, b56, b57, b58, b59;
    bit b60, b61, b62, b63, b64, b65, b66, b67, b68, b69, b70, b71;
    bit b72, b73, b74, b75, b76, b77, b78, b79, b80, b81, b82, b83;
    bit b84, b85, b86, b87, b88, b89, b90, b91, b92, b93, b94, b95;
    bit b96, b97, b98, b99, b100, b101, b102, b103, b104, b105, b106, b107;
    bit b108, b109, b110, b111, b112, b113, b114, b115, b116, b117, b118, b119;
    bit b120, b121, b122, b123, b124, b125, b126, b127, b128, b129, b130, b131;
    bit b132, b133, b134, b135, b136, b137, b138, b139, b140, b141, b142, b143;
    bit b144, b145, b146, b147, b148, b149, b150, b151, b152, b153, b154, b155;
    bit b156, b157, b158, b159, b160, b161, b162, b163, b164, b165, b166, b167;
    bit b168, b169, b170, b171, b172, b173, b174, b175, b176, b177, b178, b179;
    bit b180, b181, b182, b183, b184, b185, b186, b187, b188, b189, b190, b191;
    bit b192, b193, b194, b195, b196, b197, b198, b199, b200, b201, b202, b203;
    bit b204, b205, b206, b207, b208, b209, b210, b211, b212, b213, b214, b215;
    bit b216, b217, b218, b219, b220, b221, b222, b223, b224, b225, b226, b227;
    bit b228, b229, b230, b231, b232, b233, b234, b235, b236, b237, b238, b239;
    bit b240, b241, b242, b243, b244, b245, b246, b247, b248, b249, b250, b251;
    bit b252, b253, b254, b255, b256, b257, b258, b259, b260, b261, b262, b263;
    bit b264, b265, b266, b267, b268, b269, b270, b271, b272, b273, b274, b275;
    bit b276, b277, b278, b279, b280, b281, b282, b283, b284, b285, b286, b287;
    bit b288, b289, b290, b291, b292, b293, b294, b295, b296, b297, b298, b299;
  } wide_t;
  wide_t value;
  string left = "xy", right = "z";
  initial begin
    $monitor("%s%s %p", left, right, value);
    #1 left = "x";
    right = "yz";
    #1 value.b299 = 1;
    value.b299 = 0;
    #1 value.b299 = 1;
    #1 $finish(0);
  end
endmodule

// CHECK: xyz '{first:{{.*}}b299:0}
// CHECK-NEXT: xyz '{first:{{.*}}b299:0}
// CHECK-NEXT: xyz '{first:{{.*}}b299:1}
