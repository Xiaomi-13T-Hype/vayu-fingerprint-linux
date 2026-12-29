// SPDX-License-Identifier: GPL-2.0-only
#include <linux/clk.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_clk.h>

static const unsigned int clk_ids[] = {
	121, 122, /* GCC_QUPV3_WRAP_0_M_AHB_CLK, S_AHB */
	123, 124, /* GCC_QUPV3_WRAP_1_M_AHB_CLK, S_AHB */
	81, 85, 87, 91, 93, /* WRAP0_S0, S2, S3, S5, S6 */
	97, 101, 103, 107,  /* WRAP1_S0, S2, S3, S5 */
};

static struct clk *clks[ARRAY_SIZE(clk_ids)];

static int __init qco_init(void)
{
	struct device_node *np = of_find_compatible_node(NULL, NULL, "qcom,gcc-sm8150");
	int i, ok = 0;

	if (!np) {
		pr_err("qup_clk_on: qcom,gcc-sm8150 not found\n");
		return -ENODEV;
	}
	for (i = 0; i < ARRAY_SIZE(clk_ids); i++) {
		struct of_phandle_args args = { .np = np, .args_count = 1, .args = { clk_ids[i] } };
		struct clk *c = of_clk_get_from_provider(&args);
		if (IS_ERR(c)) {
			pr_warn("qup_clk_on: clk %u get err %ld\n", clk_ids[i], PTR_ERR(c));
			continue;
		}
		if (clk_prepare_enable(c) == 0) {
			clks[i] = c;
			ok++;
		} else {
			clk_put(c);
		}
	}
	of_node_put(np);
	pr_info("qup_clk_on: enabled %d/%zu QUPV3 clocks\n", ok, ARRAY_SIZE(clk_ids));
	return 0;
}

static void __exit qco_exit(void)
{
	int i;
	for (i = 0; i < ARRAY_SIZE(clk_ids); i++) {
		if (clks[i]) {
			clk_disable_unprepare(clks[i]);
			clk_put(clks[i]);
		}
	}
}

module_init(qco_init);
module_exit(qco_exit);
MODULE_LICENSE("GPL");
