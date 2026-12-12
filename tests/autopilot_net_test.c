// The autopilot's network: planning over stakes and stretches, gears and owners, removing a stake.
// clang -Iinclude -o build/autopilot_net_test tests/autopilot_net_test.c -framework CoreGraphics -lobjc && build/autopilot_net_test
#include "../examples/autopilot/autopilot.c"
#include <assert.h>

void ml_log(const char *f, ...) { (void)f; }
void ml_pose(uintptr_t m, double out[3]) { (void)m; out[0] = out[1] = out[2] = 0; }
float ml_yaw(uintptr_t m) { (void)m; return 0; }
uintptr_t *ml_machines(uintptr_t s, size_t *n) { (void)s; *n = 0; return 0; }
uintptr_t ml_controlled(uintptr_t s) { (void)s; return 0; }
int ml_is_walker(uintptr_t m) { (void)m; return 0; }
void ml_on_site_step(void (*f)(uintptr_t)) { (void)f; }
void ml_on_frame(void (*f)(void)) { (void)f; }
void autopilot_ui_frame(void) {}

int main(void) {
    for (int i = 0; i < 4; i++) add_node(i * 10.0f, 0, 0);   // a road 0-1-2-3 along x
    add_node(20, 0, 10);                                     // 4: a spur off 2, backed into
    for (int i = 0; i < 3; i++) set_link(i, i + 1, 1, "");
    set_link(2, 4, 2, "hauler");
    Link *spur = &ap_links[find_link(2, 4)];
    assert(spur->g[0] == 2 && spur->g[1] == 1);   // backed in, driven out forward

    dijkstra(0, "hauler");
    assert(make_path(0, 4) && ap_np == 4);
    assert(ap_path[0].node == 0 && ap_path[3].node == 4 && ap_path[3].rev == 1 && ap_path[2].rev == 0);
    assert(point_speed(2) == 0);   // the gear changes at stake 2: stop there

    dijkstra(0, "loader");
    assert(!make_path(0, 4));   // the hauler's spur is not the loader's

    ap_nodes[3].type = 2, ap_nodes[0].type = 1;
    dijkstra(1, "loader");
    assert(nearest_of_type(1, 2) == 3 && nearest_of_type(1, 1) == 0);

    set_link(3, 0, 1, "");   // a loop: 3 joins 0
    del_node(1);             // the stretches at 1 go, the stakes after it move down
    assert(ap_nn == 4 && find_link(0, 1) == -1 && find_link(1, 2) >= 0 && find_link(2, 0) >= 0 && find_link(1, 3) >= 0);
    puts("autopilot network: ok");
    return 0;
}
