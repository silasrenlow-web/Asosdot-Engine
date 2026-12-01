/**************************************************************************/
/*  renderer_scene_cull_true_reflection.cpp                               */
/**************************************************************************/
/*  Asosdot True Reflection: reflections of the real scene on surfaces    */
/*  whose material asks for one: planar for flat, a live cubemap for      */
/*  curved.                                                               */
/**************************************************************************/

#include "renderer_scene_cull.h"

#include "core/config/project_settings.h"
#include "servers/rendering/renderer_compositor.h"
#include "servers/rendering/rendering_server.h"
#include "servers/rendering/rendering_server_globals.h"
#include "servers/rendering/storage/camera_attributes_storage.h"

// How it works.
//
// A planar reflection is exact: what a flat mirror shows is the scene seen from
// the camera mirrored in the mirror's plane. So for each reflecting plane on
// screen the scene is rendered once more from that mirrored camera, with the
// same projection, before the main pass. A point on the mirror then lands on
// the same pixel in both images, so the main pass reads its reflection at its
// own screen position, and the reflected scene is lit by every light, shadow and
// texture exactly like the real one.
//
// The material only says "reflect here"; the plane comes from the mesh. An
// object whose reflecting faces lie in one plane (checked once per mesh, the
// vertices are read back, and cached) is treated as flat. Objects on the same
// plane (a tiled floor, a row of windows) share one render.
//
// A curved object (an eyeball, a chrome ball, a car body) has no single mirror
// camera. It gets a cubemap instead: the scene rendered in all six directions
// from the object's centre, looked up by reflection direction. For something
// small next to what it reflects, like an eye, that is all but exact; for a
// large one, nearby things are slightly misplaced (parallax). The capture's near
// plane is the object's own radius, so meshes inside it (an eye's iris and
// sclera under the cornea) don't block its view. Faces are refreshed a few per
// frame, all six when an object first gets a slot.

namespace {

// Flatness allowed of a reflecting surface, relative to its size, with floor and
// ceiling values so tiny props aren't held to the micrometre and a big floor's
// tiling bevels still count as flat.
constexpr float TRUE_REFLECTION_FLATNESS = 0.005f;
constexpr float TRUE_REFLECTION_FLATNESS_MIN = 0.001f;
constexpr float TRUE_REFLECTION_FLATNESS_MAX = 0.03f;

// The transform that mirrors space in p_plane (normal . x = d).
Transform3D _true_reflection_mirror(const Plane &p_plane) {
	const Vector3 n = p_plane.normal;
	const Basis basis(
			1.0f - 2.0f * n.x * n.x, -2.0f * n.x * n.y, -2.0f * n.x * n.z,
			-2.0f * n.y * n.x, 1.0f - 2.0f * n.y * n.y, -2.0f * n.y * n.z,
			-2.0f * n.z * n.x, -2.0f * n.z * n.y, 1.0f - 2.0f * n.z * n.z);
	return Transform3D(basis, n * (2.0f * p_plane.d));
}

// The six cube face cameras: each looks down an axis (+X, -X, +Y, -Y, +Z, -Z).
// The scene shader picks the face and its UV with these same vectors.
const Vector3 TRUE_REFLECTION_CUBE_FORWARD[6] = {
	Vector3(1, 0, 0), Vector3(-1, 0, 0), Vector3(0, 1, 0), Vector3(0, -1, 0), Vector3(0, 0, 1), Vector3(0, 0, -1)
};
const Vector3 TRUE_REFLECTION_CUBE_UP[6] = {
	Vector3(0, 1, 0), Vector3(0, 1, 0), Vector3(0, 0, -1), Vector3(0, 0, 1), Vector3(0, 1, 0), Vector3(0, 1, 0)
};

Transform3D _true_reflection_cube_face(uint32_t p_face, const Vector3 &p_origin) {
	const Vector3 forward = TRUE_REFLECTION_CUBE_FORWARD[p_face];
	const Vector3 up = TRUE_REFLECTION_CUBE_UP[p_face];
	Basis basis;
	basis.set_columns(forward.cross(up), up, -forward);
	return Transform3D(basis, p_origin);
}

} // namespace

RendererSceneCull::TrueReflectionSurfaceFit RendererSceneCull::_true_reflection_fit_surface(RID p_mesh, int p_surface) const {
	TrueReflectionSurfaceFit fit;
	fit.computed = true;

	const RenderingServerTypes::SurfaceData surface = RSG::mesh_storage->mesh_get_surface(p_mesh, p_surface);
	if (surface.primitive != RSE::PRIMITIVE_TRIANGLES || !(surface.format & RSE::ARRAY_FORMAT_VERTEX)) {
		return fit;
	}
	const Array arrays = RenderingServer::get_singleton()->mesh_create_arrays_from_surface_data(surface);
	if (arrays.size() <= RSE::ARRAY_VERTEX || arrays[RSE::ARRAY_VERTEX].get_type() != Variant::PACKED_VECTOR3_ARRAY) {
		return fit;
	}
	const PackedVector3Array vertices = arrays[RSE::ARRAY_VERTEX];
	if (vertices.size() < 3) {
		return fit;
	}
	PackedInt32Array indices;
	if (arrays.size() > RSE::ARRAY_INDEX && arrays[RSE::ARRAY_INDEX].get_type() == Variant::PACKED_INT32_ARRAY) {
		indices = arrays[RSE::ARRAY_INDEX];
	}

	const Vector3 *v = vertices.ptr();
	const int vertex_count = vertices.size();
	const int triangle_count = indices.is_empty() ? vertex_count / 3 : indices.size() / 3;

	// The normal is the area weighted sum of the triangle normals. Triangles
	// facing the other way are turned around first, so a double sided mirror
	// (front and back faces) adds up instead of cancelling.
	Vector3 normal_sum;
	Vector3 reference;
	for (int t = 0; t < triangle_count; t++) {
		const int i0 = indices.is_empty() ? t * 3 + 0 : indices[t * 3 + 0];
		const int i1 = indices.is_empty() ? t * 3 + 1 : indices[t * 3 + 1];
		const int i2 = indices.is_empty() ? t * 3 + 2 : indices[t * 3 + 2];
		if (i0 >= vertex_count || i1 >= vertex_count || i2 >= vertex_count) {
			continue;
		}
		Vector3 cross = (v[i1] - v[i0]).cross(v[i2] - v[i0]);
		if (reference == Vector3()) {
			reference = cross;
		} else if (cross.dot(reference) < 0.0f) {
			cross = -cross;
		}
		normal_sum += cross;
	}
	if (normal_sum.length_squared() <= CMP_EPSILON2) {
		return fit;
	}
	const Vector3 normal = normal_sum.normalized();

	AABB bounds(v[0], Vector3());
	double d_sum = 0.0;
	for (int i = 0; i < vertex_count; i++) {
		bounds.expand_to(v[i]);
		d_sum += normal.dot(v[i]);
	}
	const float d = float(d_sum / vertex_count);

	float thickness = 0.0f;
	for (int i = 0; i < vertex_count; i++) {
		thickness = MAX(thickness, Math::abs(normal.dot(v[i]) - d));
	}

	const float allowed = CLAMP(bounds.size.length() * TRUE_REFLECTION_FLATNESS, TRUE_REFLECTION_FLATNESS_MIN, TRUE_REFLECTION_FLATNESS_MAX);
	fit.planar = thickness <= allowed;
	fit.plane = Plane(normal, d);
	fit.thickness = thickness;
	return fit;
}

void RendererSceneCull::_true_reflection_update_instance(Instance *p_instance, const LocalVector<RID> &p_surface_materials) const {
	bool wants = false;
	bool planar = false;
	Plane plane;
	float thickness = 0.0f;

	if (p_instance->base_type == RSE::INSTANCE_MESH && p_instance->base.is_valid()) {
		const RID mesh = p_instance->base;
		TrueReflectionMeshFit *mesh_fit = nullptr;
		planar = true;

		for (uint32_t i = 0; i < p_surface_materials.size(); i++) {
			if (p_surface_materials[i].is_null() || !RSG::material_storage->material_uses_true_reflection(p_surface_materials[i])) {
				continue;
			}
			wants = true;

			if (!mesh_fit) {
				// A changed mesh keeps its RID, so the cache is checked against
				// what can be had without a read back: its bounds and surfaces.
				const AABB aabb = RSG::mesh_storage->mesh_get_aabb(mesh, RID());
				mesh_fit = true_reflection_mesh_fits.getptr(mesh);
				if (!mesh_fit || mesh_fit->aabb != aabb || mesh_fit->surfaces.size() != p_surface_materials.size()) {
					TrueReflectionMeshFit fresh;
					fresh.aabb = aabb;
					fresh.surfaces.resize(p_surface_materials.size());
					true_reflection_mesh_fits[mesh] = fresh;
					mesh_fit = true_reflection_mesh_fits.getptr(mesh);
				}
			}

			TrueReflectionSurfaceFit &fit = mesh_fit->surfaces[i];
			if (!fit.computed) {
				fit = _true_reflection_fit_surface(mesh, i);
			}
			if (!fit.planar) {
				planar = false;
				continue;
			}

			if (thickness == 0.0f && plane.normal == Vector3()) {
				plane = fit.plane;
				thickness = fit.thickness;
				continue;
			}

			// Every reflecting surface of one object must share the plane.
			Plane other = fit.plane;
			if (other.normal.dot(plane.normal) < 0.0f) {
				other = -other;
			}
			const float slack = MAX(thickness, fit.thickness) + TRUE_REFLECTION_FLATNESS_MIN;
			if (other.normal.dot(plane.normal) < 0.9995f || Math::abs(other.d - plane.d) > slack) {
				planar = false;
			}
			thickness = MAX(thickness, fit.thickness);
		}
	}

	p_instance->true_reflection_planar = wants && planar;
	p_instance->true_reflection_plane = plane;
	p_instance->true_reflection_thickness = thickness;

	if (wants && p_instance->scenario) {
		if (!p_instance->true_reflection_item.in_list()) {
			p_instance->scenario->true_reflection_instances.add(&p_instance->true_reflection_item);
		}
	} else if (p_instance->true_reflection_item.in_list() && p_instance->scenario) {
		p_instance->scenario->true_reflection_instances.remove(&p_instance->true_reflection_item);
	}
}

void RendererSceneCull::_true_reflection_free_targets(TrueReflectionViewport &p_viewport) {
	for (TrueReflectionTarget &target : p_viewport.targets) {
		target.buffers.unref();
		if (target.render_target.is_valid()) {
			RSG::texture_storage->render_target_free(target.render_target);
			target.render_target = RID();
		}
		target.size = Size2i();
	}
}

void RendererSceneCull::_true_reflection_free_cube(TrueReflectionCube &p_cube) {
	p_cube.buffers.unref();
	if (p_cube.render_target.is_valid()) {
		RSG::texture_storage->render_target_free(p_cube.render_target);
	}
	p_cube = TrueReflectionCube();
}

void RendererSceneCull::_true_reflection_configure_target(RID &r_render_target, Ref<RenderSceneBuffers> &r_buffers, const Size2i &p_size) {
	if (r_render_target.is_null()) {
		r_render_target = RSG::texture_storage->render_target_create();
		r_buffers = scene_render->render_buffers_create();
	}
	RSG::texture_storage->render_target_set_size(r_render_target, p_size.x, p_size.y, 1);
	RenderSceneBuffersConfiguration config;
	config.set_render_target(r_render_target);
	config.set_internal_size(p_size);
	config.set_target_size(p_size);
	config.set_view_count(1);
	config.set_scaling_3d_mode(RSE::VIEWPORT_SCALING_3D_MODE_OFF);
	config.set_msaa_3d(RSE::VIEWPORT_MSAA_DISABLED);
	config.set_screen_space_aa(RSE::VIEWPORT_SCREEN_SPACE_AA_DISABLED);
	config.set_fsr_sharpness(0.0f);
	config.set_texture_mipmap_bias(0.0f);
	config.set_use_taa(false);
	config.set_use_debanding(false);
	r_buffers->configure(&config);
}

void RendererSceneCull::finalize() {
	for (KeyValue<RID, TrueReflectionViewport> &E : true_reflection_viewports) {
		_true_reflection_free_targets(E.value);
	}
	true_reflection_viewports.clear();
	for (TrueReflectionCube &cube : true_reflection_cubes) {
		_true_reflection_free_cube(cube);
	}
}

void RendererSceneCull::_true_reflection_clear_assignments() {
	for (Instance *instance : true_reflection_assigned) {
		InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(instance->base_data);
		if (geom && geom->geometry_instance) {
			geom->geometry_instance->set_true_reflection_layer(-1);
		}
	}
	true_reflection_assigned.clear();
	scene_render->true_reflection_set_sources(nullptr, 0, nullptr, 0);
}

void RendererSceneCull::_render_true_reflections(const RendererSceneRender::CameraData *p_camera_data, const Ref<RenderSceneBuffers> &p_render_buffers, RID p_environment, RID p_camera_attributes, uint32_t p_visible_layers, RID p_scenario, RID p_viewport, Size2 p_viewport_size, RID p_shadow_atlas, float p_screen_mesh_lod_threshold, float p_window_output_max_value) {
	const uint64_t frame = RSG::rasterizer->get_frame_number();

	// Viewports and objects that stopped asking (closed editor tabs, freed
	// SubViewports that never left their world, objects gone or off screen) give
	// their images back after a while.
	{
		LocalVector<RID> stale;
		for (KeyValue<RID, TrueReflectionViewport> &E : true_reflection_viewports) {
			if (E.key != p_viewport && E.value.last_used_frame + 120 < frame) {
				_true_reflection_free_targets(E.value);
				stale.push_back(E.key);
			}
		}
		for (const RID &rid : stale) {
			true_reflection_viewports.erase(rid);
		}
		for (TrueReflectionCube &cube : true_reflection_cubes) {
			if (cube.render_target.is_valid() && cube.last_used_frame + 120 < frame) {
				_true_reflection_free_cube(cube);
			}
		}
	}

	Scenario *scenario = scenario_owner.get_or_null(p_scenario);
	const int max_planar = CLAMP(int(GLOBAL_GET_CACHED(int, "rendering/reflections/true_reflection/max_reflections")), 0, int(RendererSceneRender::MAX_TRUE_REFLECTIONS));
	const int max_curved = CLAMP(int(GLOBAL_GET_CACHED(int, "rendering/reflections/true_reflection/max_curved_reflections")), 0, int(RendererSceneRender::MAX_TRUE_REFLECTION_CUBES));
	// Stereo would need one mirrored render per eye; not supported yet, so XR
	// keeps the usual reflections.
	if (!scenario || scenario->true_reflection_instances.first() == nullptr || (max_planar == 0 && max_curved == 0) || p_render_buffers.is_null() ||
			p_camera_data->view_count != 1 || true_reflection_rendering || !scene_render->true_reflection_is_supported()) {
		return;
	}

	/* Find the reflecting planes and curved objects the camera can see. */

	struct Group {
		Plane plane;
		float thickness = 0.0f;
		float score = 0.0f;
		LocalVector<Instance *> instances;
	};
	LocalVector<Group> groups;

	struct Curved {
		Instance *instance = nullptr;
		float score = 0.0f;
	};
	LocalVector<Curved> curved;

	const Transform3D &cam_transform = p_camera_data->main_transform;
	const Vector3 cam_position = cam_transform.origin;
	const Frustum frustum(p_camera_data->main_projection.get_projection_planes(cam_transform));

	for (SelfList<Instance> *E = scenario->true_reflection_instances.first(); E; E = E->next()) {
		Instance *ins = E->self();
		if (!ins->visible || ins->array_index < 0 || !(ins->layer_mask & p_visible_layers) ||
				ins->true_reflection_visibility == RSE::TRUE_REFLECTION_VISIBILITY_ONLY) {
			continue;
		}
		if (!scenario->instance_aabbs[ins->array_index].in_frustum(frustum)) {
			continue;
		}

		// How much of the screen it can take: size over distance.
		const AABB &box = ins->transformed_aabb;
		const Vector3 closest = cam_position.clamp(box.position, box.position + box.size);
		const float score = box.size.length() / MAX(closest.distance_to(cam_position), 0.25f);

		if (!ins->true_reflection_planar) {
			if (max_curved > 0) {
				Curved c;
				c.instance = ins;
				c.score = score;
				curved.push_back(c);
			}
			continue;
		}
		if (max_planar == 0) {
			continue;
		}

		Plane plane = ins->transform.xform(ins->true_reflection_plane);
		plane.normalize();
		const Vector3 scale = ins->transform.basis.get_scale().abs();
		const float thickness = ins->true_reflection_thickness * MAX(scale.x, MAX(scale.y, scale.z));

		// A mirror reflects toward the side the camera is on, whichever face
		// that is. A camera inside the surface sees no reflection at all.
		const float side = plane.distance_to(cam_position);
		if (Math::abs(side) <= thickness + TRUE_REFLECTION_FLATNESS_MIN) {
			continue;
		}
		if (side < 0.0f) {
			plane = -plane;
		}

		Group *group = nullptr;
		for (Group &g : groups) {
			const float slack = MAX(g.thickness, thickness) + 0.005f;
			if (g.plane.normal.dot(plane.normal) > 0.9995f && Math::abs(g.plane.d - plane.d) <= slack) {
				group = &g;
				break;
			}
		}
		if (!group) {
			groups.push_back(Group());
			group = &groups[groups.size() - 1];
			group->plane = plane;
		}
		group->thickness = MAX(group->thickness, thickness);
		group->score += score;
		group->instances.push_back(ins);
	}

	if (groups.is_empty() && curved.is_empty()) {
		return;
	}

	// When there are more than the renders allowed, the biggest on screen win.
	struct GroupSort {
		_FORCE_INLINE_ bool operator()(const Group &p_a, const Group &p_b) const {
			return p_a.score > p_b.score;
		}
	};
	struct CurvedSort {
		_FORCE_INLINE_ bool operator()(const Curved &p_a, const Curved &p_b) const {
			return p_a.score > p_b.score;
		}
	};
	groups.sort_custom<GroupSort>();
	curved.sort_custom<CurvedSort>();
	const uint32_t plane_count = MIN(groups.size(), uint32_t(max_planar));
	if (curved.size() > uint32_t(max_curved)) {
		curved.resize(max_curved);
	}

	// The mirrored views skip what would need buffers of their own or would
	// change the image itself; the main frame applies those on top.
	const RID environment = p_environment.is_valid() ? scene_render->environment_get_true_reflection_copy(p_environment) : RID();
	const RID source_attributes = p_camera_attributes.is_valid() ? p_camera_attributes : scenario->camera_attributes;
	const RID camera_attributes = source_attributes.is_valid() ? RSG::camera_attributes->camera_attributes_get_true_reflection_copy(source_attributes) : RID();

	// Only the 20 user layers: the editor keeps its grid and gizmos on the layers
	// above, and a mirror in the 3D view should show the scene, not the tools.
	const uint32_t reflected_layers = p_visible_layers & 0xFFFFF;

	// Which reflection each instance samples is only handed out once every
	// capture is done: during a capture, a reflecting surface seen in another
	// one must sample nothing rather than an image not bound yet.
	struct Assignment {
		Instance *instance = nullptr;
		int32_t layer = -1;
	};
	LocalVector<Assignment> assignments;

	/* Flat: render each plane from the mirrored camera. */

	Ref<RenderSceneBuffers> planar_sources[RendererSceneRender::MAX_TRUE_REFLECTIONS];

	if (plane_count > 0) {
		TrueReflectionViewport &targets = true_reflection_viewports[p_viewport];
		targets.last_used_frame = frame;

		const float resolution_scale = CLAMP(float(GLOBAL_GET_CACHED(float, "rendering/reflections/true_reflection/resolution_scale")), 0.1f, 1.0f);
		const Size2i size(MAX(8, int(p_viewport_size.x * resolution_scale)), MAX(8, int(p_viewport_size.y * resolution_scale)));

		for (uint32_t i = 0; i < plane_count; i++) {
			Group &group = groups[i];
			TrueReflectionTarget &target = targets.targets[i];
			if (target.render_target.is_null() || target.size != size) {
				_true_reflection_configure_target(target.render_target, target.buffers, size);
				target.size = size;
			}

			RendererSceneRender::CameraData mirrored = *p_camera_data;
			mirrored.set_camera(_true_reflection_mirror(group.plane) * cam_transform, p_camera_data->main_projection, p_camera_data->is_orthogonal, p_camera_data->vaspect, Vector2(), 0.0f, reflected_layers);
			mirrored.true_reflection_pass = true;
			mirrored.true_reflection_clip_plane = group.plane;
			mirrored.true_reflection_clip_offset = group.thickness + 0.002f;

			// The reflecting surfaces sit on the clip plane; leave them out outright
			// rather than trust the offset with a floor that isn't perfectly flat.
			for (Instance *ins : group.instances) {
				scenario->instance_data[ins->array_index].flags |= InstanceData::FLAG_TRUE_REFLECTION_SKIP;
			}

			true_reflection_rendering = true;
			RENDER_TIMESTAMP("> Render True Reflection " + itos(i));
			_render_scene(&mirrored, target.buffers, environment, camera_attributes, RID(), reflected_layers, 0, 0, 0.0f, p_scenario, p_viewport, p_shadow_atlas, RID(), -1, p_screen_mesh_lod_threshold, p_window_output_max_value, true, nullptr);
			RENDER_TIMESTAMP("< Render True Reflection " + itos(i));
			true_reflection_rendering = false;

			for (Instance *ins : group.instances) {
				scenario->instance_data[ins->array_index].flags &= ~InstanceData::FLAG_TRUE_REFLECTION_SKIP;
			}

			scene_render->true_reflection_finish(target.buffers);
			planar_sources[i] = target.buffers;

			for (Instance *ins : group.instances) {
				assignments.push_back({ ins, int32_t(i) });
			}
		}
	}

	/* Curved: capture a cubemap from each object's centre. */

	Ref<RenderSceneBuffers> cube_sources[RendererSceneRender::MAX_TRUE_REFLECTION_CUBES];
	uint32_t cube_count = 0;

	if (!curved.is_empty()) {
		const int resolution = CLAMP(int(GLOBAL_GET_CACHED(int, "rendering/reflections/true_reflection/curved_resolution")), 16, 1024);
		const uint32_t faces_per_frame = uint32_t(CLAMP(int(GLOBAL_GET_CACHED(int, "rendering/reflections/true_reflection/curved_faces_per_frame")), 1, 6));
		const float z_far = p_camera_data->main_projection.get_z_far();

		// Keep each object in the slot it had, so it keeps its finished faces.
		int slot_of[RendererSceneRender::MAX_TRUE_REFLECTION_CUBES];
		bool slot_taken[RendererSceneRender::MAX_TRUE_REFLECTION_CUBES] = {};
		for (uint32_t c = 0; c < curved.size(); c++) {
			slot_of[c] = -1;
			for (int s = 0; s < RendererSceneRender::MAX_TRUE_REFLECTION_CUBES; s++) {
				if (true_reflection_cubes[s].owner == curved[c].instance->self) {
					slot_of[c] = s;
					slot_taken[s] = true;
					break;
				}
			}
		}
		// Newcomers take a slot no object on screen holds and no other camera
		// used this frame (it may be sampling it).
		for (uint32_t c = 0; c < curved.size(); c++) {
			if (slot_of[c] >= 0) {
				continue;
			}
			for (int s = 0; s < RendererSceneRender::MAX_TRUE_REFLECTION_CUBES; s++) {
				if (!slot_taken[s] && true_reflection_cubes[s].last_used_frame != frame) {
					slot_of[c] = s;
					slot_taken[s] = true;
					TrueReflectionCube &cube = true_reflection_cubes[s];
					cube.owner = curved[c].instance->self;
					cube.complete = false;
					cube.next_face = 0;
					cube.updated_frame = 0;
					break;
				}
			}
		}

		for (uint32_t c = 0; c < curved.size(); c++) {
			if (slot_of[c] < 0) {
				continue;
			}
			Instance *ins = curved[c].instance;
			TrueReflectionCube &cube = true_reflection_cubes[slot_of[c]];
			cube.last_used_frame = frame;

			// Another camera already brought it up to date this frame.
			if (cube.updated_frame != frame) {
				if (cube.render_target.is_null() || cube.size != resolution) {
					_true_reflection_configure_target(cube.render_target, cube.buffers, Size2i(resolution, resolution));
					cube.size = resolution;
					cube.complete = false;
				}

				// From the centre, with the near plane at the object's own surface:
				// whatever lies inside it (an eye's iris and sclera) stays out.
				const AABB &box = ins->transformed_aabb;
				const Vector3 centre = box.get_center();
				const float radius = MAX(0.01f, 0.5f * MIN(box.size.x, MIN(box.size.y, box.size.z)));
				Projection projection;
				projection.set_perspective(90.0f, 1.0f, radius, MAX(z_far, radius * 2.0f), false);

				scenario->instance_data[ins->array_index].flags |= InstanceData::FLAG_TRUE_REFLECTION_SKIP;
				const uint32_t faces = cube.complete ? faces_per_frame : 6;
				for (uint32_t f = 0; f < faces; f++) {
					const uint32_t face = cube.next_face;
					cube.next_face = (cube.next_face + 1) % 6;

					RendererSceneRender::CameraData face_camera = *p_camera_data;
					face_camera.set_camera(_true_reflection_cube_face(face, centre), projection, false, false, Vector2(), 0.0f, reflected_layers);
					face_camera.true_reflection_pass = false; // Nothing to clip.

					true_reflection_rendering = true;
					RENDER_TIMESTAMP("> Render True Reflection Cube Face " + itos(face));
					_render_scene(&face_camera, cube.buffers, environment, camera_attributes, RID(), reflected_layers, 0, 0, 0.0f, p_scenario, p_viewport, p_shadow_atlas, RID(), -1, p_screen_mesh_lod_threshold, p_window_output_max_value, true, nullptr);
					RENDER_TIMESTAMP("< Render True Reflection Cube Face " + itos(face));
					true_reflection_rendering = false;

					scene_render->true_reflection_store_cube_face(cube.buffers, face);
				}
				scenario->instance_data[ins->array_index].flags &= ~InstanceData::FLAG_TRUE_REFLECTION_SKIP;

				cube.complete = true;
				cube.updated_frame = frame;
			}

			cube_sources[slot_of[c]] = cube.buffers;
			cube_count = MAX(cube_count, uint32_t(slot_of[c] + 1));
			assignments.push_back({ ins, int32_t(RendererSceneRender::MAX_TRUE_REFLECTIONS + slot_of[c]) });
		}
	}

	for (const Assignment &assignment : assignments) {
		InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(assignment.instance->base_data);
		if (geom && geom->geometry_instance) {
			geom->geometry_instance->set_true_reflection_layer(assignment.layer);
			true_reflection_assigned.push_back(assignment.instance);
		}
	}

	scene_render->true_reflection_set_sources(planar_sources, plane_count, cube_sources, cube_count);
}
