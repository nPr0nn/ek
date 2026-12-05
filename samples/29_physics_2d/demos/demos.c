// demos.c: every demo, one file each, in Box2D's categories.
#include "shared_human.c"
#include "shared_donut.c"
#include "shared_car.c"
#include "shared_doohickey.c"

#include "bodies_body_type.c"
#include "bodies_weeble.c"
#include "bodies_sleep.c"
#include "bodies_bad.c"
#include "bodies_pivot.c"
#include "bodies_kinematic.c"
#include "bodies_mixed_locks.c"
#include "bodies_set_velocity.c"
#include "bodies_wake_touching.c"

#include "shapes_chain_shape.c"
#include "shapes_chain_segment.c"
#include "shapes_compound.c"
#include "shapes_filter.c"
#include "shapes_custom_filter.c"
#include "shapes_friction.c"
#include "shapes_rolling_resistance.c"
#include "shapes_conveyor_belt.c"
#include "shapes_tangent_speed.c"
#include "shapes_modify_geometry.c"
#include "shapes_chain_link.c"
#include "shapes_rounded.c"
#include "shapes_ellipse.c"
#include "shapes_offset.c"
#include "shapes_explosion.c"
#include "shapes_recreate_static.c"
#include "shapes_wind.c"

#include "stacking_single_box.c"
#include "stacking_tilted_stack.c"
#include "stacking_vertical_stack.c"
#include "stacking_circle_stack.c"
#include "stacking_capsule_stack.c"
#include "stacking_cliff.c"
#include "stacking_arch.c"
#include "stacking_double_domino.c"
#include "stacking_confined.c"
#include "stacking_card_house.c"

#include "events_sensor_funnel.c"
#include "events_sensor_bookend.c"
#include "events_foot_sensor.c"
#include "events_contact.c"
#include "events_body_move.c"
#include "events_sensor_types.c"
#include "events_joint.c"
#include "events_persistent_contact.c"
#include "events_sensor_hits.c"
#include "events_projectile.c"
#include "events_circle_impulse.c"

#include "joints_distance.c"
#include "joints_motor.c"
#include "joints_top_down_friction.c"
#include "joints_filter.c"
#include "joints_revolute.c"
#include "joints_prismatic.c"
#include "joints_wheel.c"
#include "joints_bridge.c"
#include "joints_ball_and_chain.c"
#include "joints_cantilever.c"
#include "joints_locked.c"
#include "joints_motion_lock.c"
#include "joints_breakable.c"
#include "joints_separation.c"
#include "joints_user_constraint.c"
#include "joints_driving.c"
#include "joints_ragdoll.c"
#include "joints_soft_body.c"
#include "joints_doohickey.c"
#include "joints_scissor_lift.c"
#include "joints_gear_lift.c"
#include "joints_door.c"
#include "joints_scale_ragdoll.c"
#include "joints_theo_jansen.c"
#include "joints_desk_lamp.c"

#include "collision_shape_distance.c"
#include "collision_dynamic_tree.c"
#include "collision_ray_cast.c"
#include "collision_cast_world.c"
#include "collision_overlap_world.c"
#include "collision_manifold.c"
#include "collision_smooth_manifold.c"
#include "collision_shape_cast.c"
#include "collision_time_of_impact.c"
#include "continuous_bounce_house.c"
#include "continuous_bounce_humans.c"
#include "continuous_chain_drop.c"
#include "continuous_chain_slide.c"
#include "continuous_segment_slide.c"
#include "continuous_skinny_box.c"
#include "continuous_ghost_bumps.c"
#include "continuous_speculative.c"
#include "continuous_pixel_imperfect.c"
#include "continuous_small.c"
#include "continuous_drop.c"
#include "continuous_polygon_chains.c"
#include "shared_wave_drop.c"
#include "continuous_wave_drop.c"
#include "restitution.c"
#include "robustness.c"
#include "issues.c"
#include "determinism.c"
#include "geometry.c"
#include "world.c"
#include "character.c"
#include "shared_benchmarks.c"
#include "benchmark.c"

static const demo_def_t *const DEMOS[] = {
  &DEMO_BODY_TYPE, &DEMO_WEEBLE, &DEMO_SLEEP, &DEMO_BAD_BODY, &DEMO_PIVOT, &DEMO_KINEMATIC, &DEMO_MIXED_LOCKS,
  &DEMO_SET_VELOCITY, &DEMO_WAKE_TOUCHING,
  &DEMO_CHAIN_SHAPE, &DEMO_CHAIN_SEGMENT, &DEMO_COMPOUND, &DEMO_SHAPE_FILTER, &DEMO_CUSTOM_FILTER, &DEMO_FRICTION, &DEMO_ROLLING_RESISTANCE, &DEMO_CONVEYOR_BELT, &DEMO_TANGENT_SPEED, &DEMO_MODIFY_GEOMETRY, &DEMO_CHAIN_LINK, &DEMO_ROUNDED, &DEMO_ELLIPSE, &DEMO_OFFSET, &DEMO_EXPLOSION, &DEMO_RECREATE_STATIC, &DEMO_WIND,
  &DEMO_SINGLE_BOX, &DEMO_TILTED_STACK, &DEMO_VERTICAL_STACK, &DEMO_CIRCLE_STACK, &DEMO_CAPSULE_STACK,
  &DEMO_CLIFF, &DEMO_ARCH, &DEMO_DOUBLE_DOMINO, &DEMO_CONFINED, &DEMO_CARD_HOUSE,
  &DEMO_SENSOR_FUNNEL, &DEMO_SENSOR_BOOKEND, &DEMO_FOOT_SENSOR, &DEMO_CONTACT_EVENT, &DEMO_BODY_MOVE, &DEMO_SENSOR_TYPES, &DEMO_JOINT_EVENT, &DEMO_PERSISTENT_CONTACT, &DEMO_SENSOR_HITS,
  &DEMO_PROJECTILE_EVENT, &DEMO_CIRCLE_IMPULSE,
  &DEMO_DISTANCE_JOINT, &DEMO_MOTOR_JOINT, &DEMO_TOP_DOWN_FRICTION, &DEMO_FILTER_JOINT,
  &DEMO_REVOLUTE, &DEMO_PRISMATIC, &DEMO_WHEEL, &DEMO_BRIDGE, &DEMO_BALL_CHAIN, &DEMO_CANTILEVER,
  &DEMO_LOCKED_JOINTS, &DEMO_MOTION_LOCK, &DEMO_BREAKABLE, &DEMO_SEPARATION, &DEMO_USER_CONSTRAINT,
  &DEMO_DRIVING, &DEMO_RAGDOLL, &DEMO_SOFT_BODY, &DEMO_DOOHICKEY, &DEMO_SCISSOR_LIFT, &DEMO_GEAR_LIFT,
  &DEMO_DOOR, &DEMO_SCALE_RAGDOLL, &DEMO_THEO_JANSEN, &DEMO_DESK_LAMP,
  &DEMO_SHAPE_DISTANCE, &DEMO_DYNAMIC_TREE, &DEMO_RAY_CAST, &DEMO_CAST_WORLD, &DEMO_OVERLAP_WORLD, &DEMO_MANIFOLD, &DEMO_SMOOTH_MANIFOLD, &DEMO_SHAPE_CAST, &DEMO_TIME_OF_IMPACT,
  &DEMO_BOUNCE_HOUSE, &DEMO_BOUNCE_HUMANS, &DEMO_CHAIN_DROP, &DEMO_CHAIN_SLIDE, &DEMO_SEGMENT_SLIDE, &DEMO_SKINNY_BOX, &DEMO_GHOST_BUMPS,
  &DEMO_SPECULATIVE_FALLBACK, &DEMO_SPECULATIVE_SLIVER, &DEMO_SPECULATIVE_GHOST, &DEMO_PIXEL_IMPERFECT,
  &DEMO_RESTITUTION_THRESHOLD, &DEMO_DROP, &DEMO_PINBALL, &DEMO_WEDGE, &DEMO_SAFETY_FACTOR, &DEMO_POLYGON_CHAINS,
  &DEMO_WAVE_DROP, &DEMO_ROUGH_WAVE_DROP,
  &DEMO_VARYING_RESTITUTION, &DEMO_SINGLE_BOX_RESTITUTION, &DEMO_SINGLE_CIRCLE_RESTITUTION, &DEMO_CIRCLE_STACK_RESTITUTION,
  &DEMO_RESTITUTION_PROPAGATION, &DEMO_BOX_RESTITUTION, &DEMO_ROTATED_BOX_RESTITUTION, &DEMO_TWO_BOX_RESTITUTION, &DEMO_CIRCLE_RESTITUTION,
  &DEMO_HIGH_MASS_RATIO1, &DEMO_HIGH_MASS_RATIO2, &DEMO_HIGH_MASS_RATIO3, &DEMO_OVERLAP_RECOVERY, &DEMO_TINY_PYRAMID, &DEMO_CART,
  &DEMO_MULTIPLE_PRISMATIC,
  &DEMO_UNSTABLE_PRISMATIC, &DEMO_UNSTABLE_WINDMILL, &DEMO_BULLET_THIN_PLATE,
  &DEMO_FALLING_HINGES, &DEMO_ROLLBACK,
  &DEMO_CONVEX_HULL, &DEMO_CHAIN_BUILDER,
  &DEMO_TILE_WORLD, &DEMO_FAR_PYRAMID, &DEMO_FAR_RAGDOLLS, &DEMO_FAR_GATE,
  &DEMO_GEOMETRIC_MOVER, &DEMO_DYNAMIC_MOVER, &DEMO_GHOST_CULLING,
  &DEMO_BENCH_BARREL, &DEMO_BENCH_BARREL24, &DEMO_BENCH_COMPOUNDS, &DEMO_BENCH_TUMBLER, &DEMO_BENCH_WASHER, &DEMO_BENCH_MANY_TUMBLERS,
  &DEMO_BENCH_LARGE_PYRAMID, &DEMO_BENCH_MANY_PYRAMIDS, &DEMO_BENCH_CREATE_DESTROY, &DEMO_BENCH_SLEEP, &DEMO_BENCH_JOINT_GRID, &DEMO_BENCH_SMASH,
  &DEMO_BENCH_LARGE_COMPOUNDS, &DEMO_BENCH_KINEMATIC, &DEMO_BENCH_CAST, &DEMO_BENCH_SPINNER, &DEMO_BENCH_RAIN, &DEMO_BENCH_SHAPE_DISTANCE,
  &DEMO_BENCH_SENSOR, &DEMO_BENCH_CAPACITY, &DEMO_BENCH_JUNKYARD, &DEMO_BENCH_QUERIES,
};
#define DEMO_COUNT ((u32)(sizeof(DEMOS) / sizeof(DEMOS[0])))
