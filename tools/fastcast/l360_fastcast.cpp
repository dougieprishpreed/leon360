// leon360: GCC plugin that makes the game code's float -> 8/16-bit integer conversions clamp, as ProDG's built them.
//
// The GameCube game was compiled with SN Systems' ProDG GCC and -mfast-cast: a float or double converted to
// u8/s8/u16/s16 went out through psq_st with a GQR set to that type, and the quantised store clamps to the type's
// range (-4 -> 0, 300 -> 255) before it truncates. CubeEvil4 compiles the game with clang and
// -fno-strict-float-cast-overflow, which does the same. GCC has no such switch: it converts to a 32-bit integer and
// keeps the low bits (-3 -> 253). Boot test 9: the light shafts by the windows of the first village house fade out as
// the camera comes near them (cEsp::ChannelSet, alpha * rate, rate < 0 close by); wrapped to 245..255, sixteen
// additive layers turned the screen white.
//
// The pass runs on GIMPLE before SSA. Every FIX_TRUNC_EXPR from a floating type to an integer type of 8 or 16 bits
// gets its operand clamped to the type's range first (MAX_EXPR, MIN_EXPR). 32-bit conversions stay as they are:
// ProDG used fctiwz for those too. Built by tools/fastcast/build.sh for each compiler; tools/build.py passes it to the
// game's units (-fplugin=...). -fplugin-arg-l360_fastcast-report=1 notes each conversion it clamps.
// (GCC's headers in this order: each needs the ones before it)
#include "gcc-plugin.h"
#include "plugin-version.h"
#include "tree.h"
#include "tree-pass.h"
#include "context.h"
#include "function.h"
#include "basic-block.h"
#include "tree-ssa-alias.h"
#include "internal-fn.h"
#include "gimple-expr.h"
#include "is-a.h"
#include "gimple.h"
#include "gimple-iterator.h"
#include "diagnostic-core.h"

int plugin_is_GPL_compatible;

namespace {

bool gReport;
unsigned gClamped;

const pass_data kPassData = {
    GIMPLE_PASS,     // type
    "l360_fastcast", // name
    OPTGROUP_NONE,   // optinfo_flags
    TV_NONE,         // tv_id
    PROP_cfg,        // properties_required
    0,               // properties_provided
    0,               // properties_destroyed
    0,               // todo_flags_start
    0,               // todo_flags_finish
};

struct FastCastPass : gimple_opt_pass {
    explicit FastCastPass(gcc::context* ctx) : gimple_opt_pass(kPassData, ctx) {}

    unsigned int execute(function* fun) override
    {
        basic_block bb;
        FOR_EACH_BB_FN (bb, fun) {
            for (gimple_stmt_iterator gsi = gsi_start_bb(bb); !gsi_end_p(gsi); gsi_next(&gsi)) {
                gimple* g = gsi_stmt(gsi);
                if (!is_gimple_assign(g) || gimple_assign_rhs_code(g) != FIX_TRUNC_EXPR) {
                    continue;
                }
                tree to = TREE_TYPE(gimple_assign_lhs(g));
                tree from = gimple_assign_rhs1(g);
                tree ft = TREE_TYPE(from);
                if (TREE_CODE(to) != INTEGER_TYPE || !SCALAR_FLOAT_TYPE_P(ft)) {
                    continue;
                }
                const unsigned bits = TYPE_PRECISION(to);
                if (bits != 8 && bits != 16) {
                    continue;
                }
                tree lo = build_real_from_int_cst(ft, TYPE_MIN_VALUE(to));
                tree hi = build_real_from_int_cst(ft, TYPE_MAX_VALUE(to));
                tree above = create_tmp_reg(ft, "l360_fc");
                tree within = create_tmp_reg(ft, "l360_fc");
                gassign* a = gimple_build_assign(above, MAX_EXPR, from, lo);
                gassign* b = gimple_build_assign(within, MIN_EXPR, above, hi);
                gimple_set_location(a, gimple_location(g));
                gimple_set_location(b, gimple_location(g));
                gsi_insert_before(&gsi, a, GSI_SAME_STMT);
                gsi_insert_before(&gsi, b, GSI_SAME_STMT);
                gimple_assign_set_rhs1(g, within);  // (before SSA: no operands to update)
                gClamped++;
                if (gReport) {
                    inform(gimple_location(g), "l360_fastcast: %s %u-bit conversion clamped",
                           TYPE_UNSIGNED(to) ? "unsigned" : "signed", bits);
                }
            }
        }
        return 0;
    }
};

} // namespace

int plugin_init(struct plugin_name_args* info, struct plugin_gcc_version* version)
{
    if (!plugin_default_version_check(version, &gcc_version)) {
        error("l360_fastcast: built for GCC %s, loaded by GCC %s", gcc_version.basever, version->basever);
        return 1;
    }
    for (int i = 0; i < info->argc; i++) {
        if (!strcmp(info->argv[i].key, "report")) {
            gReport = info->argv[i].value && info->argv[i].value[0] == '1';
        }
    }
    struct register_pass_info pass;
    pass.pass = new FastCastPass(g);
    pass.reference_pass_name = "ssa";
    pass.ref_pass_instance_number = 1;
    pass.pos_op = PASS_POS_INSERT_BEFORE;
    register_callback(info->base_name, PLUGIN_PASS_MANAGER_SETUP, nullptr, &pass);
    return 0;
}
