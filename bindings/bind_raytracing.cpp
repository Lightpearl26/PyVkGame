#include <nanobind/nanobind.h>
#include <nanobind/ndarray.h>
#include <nanobind/stl/string.h>

#include <cstring>
#include <string>
#include <vector>

#include "py_objects.hpp"

namespace pvkpy {

using namespace nb::literals;

namespace {

using FloatArray = nb::ndarray<const float, nb::ndim<1>, nb::c_contig, nb::device::cpu>;
using IndexArray = nb::ndarray<const std::uint32_t, nb::ndim<1>, nb::c_contig, nb::device::cpu>;

/// Any array-like → flat contiguous numpy array of `dtype` (lists and tuples included).
nb::object flat_array(nb::handle obj, const char* dtype) {
    nb::module_ np = nb::module_::import_("numpy");
    return np.attr("ascontiguousarray")(obj, "dtype"_a = dtype).attr("reshape")(-1);
}

pvk::Transform3x4 to_transform(nb::handle obj) {
    if (obj.is_none()) return pvk::kIdentityTransform;
    nb::object flat = flat_array(obj, "float32");
    const FloatArray a = nb::cast<FloatArray>(flat);
    pvk::Transform3x4 t = pvk::kIdentityTransform;
    if (a.shape(0) == 2 || a.shape(0) == 3) {  // translation (x, y[, z])
        t[3] = a(0);
        t[7] = a(1);
        if (a.shape(0) == 3) t[11] = a(2);
    } else if (a.shape(0) == 12) {  // 3×4 row-major
        std::memcpy(t.data(), a.data(), sizeof(float) * 12);
    } else {
        throw nb::value_error("a ray instance transform is (x, y), (x, y, z) or a 3×4 matrix");
    }
    return t;
}

pvk::RayInstance to_instance(nb::handle item, const PyRayScene& scene) {
    pvk::RayInstance out;
    nb::handle geometry = item;
    if (!nb::isinstance<PyRayGeometry>(item)) {
        if (!PySequence_Check(item.ptr()))
            throw nb::type_error("a ray instance is a RayGeometry or a tuple "
                                 "(geometry, transform[, custom_index[, mask]])");
        nb::sequence seq = nb::borrow<nb::sequence>(item);
        const std::size_t n = nb::len(seq);
        if (n < 1 || n > 4)
            throw nb::type_error("a ray instance tuple is (geometry, transform[, custom_index[, mask]])");
        geometry = seq[0];
        if (n >= 2) out.transform = to_transform(seq[1]);
        if (n >= 3) out.custom_index = nb::cast<std::uint32_t>(seq[2]);
        if (n >= 4) {
            const auto mask = nb::cast<std::uint32_t>(seq[3]);
            if (mask > 0xFF) throw nb::value_error("a ray instance mask is 8 bits (0..255)");
            out.mask = static_cast<std::uint8_t>(mask);
        }
    }
    if (!nb::isinstance<PyRayGeometry>(geometry))
        throw nb::type_error("ray instances need a RayGeometry (Renderer.create_ray_geometry)");
    const PyRayGeometry& g = nb::cast<const PyRayGeometry&>(geometry);
    g.get();
    if (g.rt != scene.rt) throw nb::value_error("this RayGeometry belongs to another renderer");
    out.geometry = g.handle;
    return out;
}

}  // namespace

void bind_raytracing(nb::module_& m, nb::class_<pvk::Renderer>& cls) {
    nb::class_<PyRayGeometry>(m, "RayGeometry",
                              "Triangles in a bottom-level acceleration structure. Place it in a "
                              "RayScene with instances.")
        .def_prop_ro("triangle_count",
                     [](const PyRayGeometry& g) { return g.get().triangle_count(g.handle); })
        .def_prop_ro("alive", [](const PyRayGeometry& g) { return g.rt && g.rt->geometry_alive(g.handle); })
        .def("release", &PyRayGeometry::release,
             "Free the geometry (once the GPU is done with it). Scenes drop its instances.")
        .def("__repr__", [](const PyRayGeometry& g) {
            if (!g.rt || !g.rt->geometry_alive(g.handle)) return std::string("<RayGeometry released>");
            return "<RayGeometry " + std::to_string(g.rt->triangle_count(g.handle)) + " triangles>";
        });

    nb::class_<PyRayScene>(m, "RayScene",
                           "Top-level acceleration structure over geometry instances. Pass it "
                           "as a uint64_t push constant and trace it with ray queries.")
        .def(
            "set_instances",
            [](PyRayScene& s, nb::iterable instances) {
                pvk::RayTracing& rt = s.get();
                std::vector<pvk::RayInstance> list;
                for (nb::handle item : instances) list.push_back(to_instance(item, s));
                rt.set_instances(s.handle, std::move(list));
            },
            "instances"_a,
            "Replace the instances: each one is a RayGeometry, or a tuple (geometry, transform"
            "[, custom_index[, mask]]) where transform is (x, y), (x, y, z) or a 3×4 matrix. "
            "The scene is rebuilt at the next end_frame(), before anything is drawn.")
        .def(
            "set_instances_array",
            [](PyRayScene& s, nb::handle geometries, nb::handle transforms,
               nb::handle geometry_index, nb::handle custom_index, nb::handle mask) {
                pvk::RayTracing& rt = s.get();
                std::vector<pvk::Handle> geoms;
                auto add_geometry = [&](nb::handle g) {
                    if (!nb::isinstance<PyRayGeometry>(g))
                        throw nb::type_error("geometries: a RayGeometry or a sequence of them");
                    const PyRayGeometry& geo = nb::cast<const PyRayGeometry&>(g);
                    geo.get();
                    if (geo.rt != s.rt) throw nb::value_error("this RayGeometry belongs to another renderer");
                    geoms.push_back(geo.handle);
                };
                if (nb::isinstance<PyRayGeometry>(geometries)) add_geometry(geometries);
                else for (nb::handle g : nb::borrow<nb::iterable>(geometries)) add_geometry(g);
                if (geoms.empty()) throw nb::value_error("geometries is empty");

                // Transforms: (n, 2) / (n, 3) translations or (n, 3, 4) row-major matrices.
                nb::module_ np = nb::module_::import_("numpy");
                nb::object t = np.attr("ascontiguousarray")(transforms, "dtype"_a = "float32");
                const nb::tuple shape = nb::cast<nb::tuple>(t.attr("shape"));
                if (nb::len(shape) < 2)
                    throw nb::value_error("transforms: an (n, 2), (n, 3) or (n, 3, 4) array");
                const std::size_t n = nb::cast<std::size_t>(shape[0]);
                std::size_t per = 1;
                for (std::size_t i = 1; i < nb::len(shape); ++i) per *= nb::cast<std::size_t>(shape[i]);
                if (per != 2 && per != 3 && per != 12)
                    throw nb::value_error("transforms: an (n, 2), (n, 3) or (n, 3, 4) array");
                nb::object tflat = t.attr("reshape")(-1);
                const FloatArray tf = nb::cast<FloatArray>(tflat);

                auto indices = [&](nb::handle obj, const char* what, nb::object& keep) -> const std::uint32_t* {
                    if (obj.is_none()) return nullptr;
                    keep = flat_array(obj, "uint32");
                    const IndexArray a = nb::cast<IndexArray>(keep);
                    if (a.shape(0) != n)
                        throw nb::value_error((std::string(what) + ": one value per instance").c_str());
                    return a.data();
                };
                nb::object keep_g, keep_c, keep_m;
                const std::uint32_t* gi = indices(geometry_index, "geometry_index", keep_g);
                const std::uint32_t* ci = indices(custom_index, "custom_index", keep_c);
                const std::uint32_t* mi = indices(mask, "mask", keep_m);

                std::vector<pvk::RayInstance> list(n);
                const float* src = tf.data();
                for (std::size_t i = 0; i < n; ++i, src += per) {
                    pvk::RayInstance& out = list[i];
                    const std::uint32_t g = gi ? gi[i] : 0u;
                    if (g >= geoms.size())
                        throw nb::value_error("geometry_index points past the geometries list");
                    out.geometry = geoms[g];
                    if (per == 12) {
                        std::memcpy(out.transform.data(), src, sizeof(float) * 12);
                    } else {
                        out.transform[3] = src[0];
                        out.transform[7] = src[1];
                        if (per == 3) out.transform[11] = src[2];
                    }
                    if (ci) out.custom_index = ci[i];
                    if (mi) {
                        if (mi[i] > 0xFF) throw nb::value_error("a ray instance mask is 8 bits (0..255)");
                        out.mask = static_cast<std::uint8_t>(mi[i]);
                    }
                }
                rt.set_instances(s.handle, std::move(list));
            },
            "geometries"_a, "transforms"_a, "geometry_index"_a = nb::none(),
            "custom_index"_a = nb::none(), "mask"_a = nb::none(),
            "Replace the instances from arrays, without a Python object per instance. "
            "geometries: a RayGeometry or a list of them; transforms: (n, 2) or (n, 3) "
            "translations, or (n, 3, 4) row-major matrices; geometry_index: (n,) indices into "
            "geometries (default 0); custom_index: (n,) 24-bit values; mask: (n,) 8-bit masks.")
        .def_prop_ro("instance_count", [](const PyRayScene& s) { return s.get().instance_count(s.handle); })
        .def_prop_ro("max_instances", [](const PyRayScene& s) { return s.get().max_instances(s.handle); })
        .def_prop_ro("address", &PyRayScene::address,
                     "Device address of the scene (what a uint64_t push constant receives).")
        .def("release", &PyRayScene::release)
        .def("__repr__", [](const PyRayScene& s) {
            if (!s.rt || !s.rt->alive()) return std::string("<RayScene released>");
            return "<RayScene " + std::to_string(s.rt->instance_count(s.handle)) + "/" +
                   std::to_string(s.rt->max_instances(s.handle)) + " instances>";
        });

    cls.def_prop_ro(
           "ray_query_supported", [](const pvk::Renderer& r) { return r.ray_tracing()->supported(); },
           "True when acceleration structures and ray queries are enabled (RTX-class GPUs; "
           "PYVKGAME_RAY_QUERY=0 turns them off).")
        .def(
            "create_ray_geometry",
            [](pvk::Renderer& r, nb::handle vertices, nb::handle indices, bool opaque) {
                const auto& rt = r.ray_tracing();
                nb::object v = flat_array(vertices, "float32");
                const FloatArray va = nb::cast<FloatArray>(v);
                std::span<const std::uint32_t> idx;
                nb::object i;
                IndexArray ia;
                if (!indices.is_none()) {
                    i = flat_array(indices, "uint32");
                    ia = nb::cast<IndexArray>(i);
                    idx = {ia.data(), ia.shape(0)};
                }
                const pvk::Handle h = rt->create_geometry({va.data(), va.shape(0)}, idx, opaque);
                return new PyRayGeometry{rt, h};
            },
            "vertices"_a, "indices"_a = nb::none(), "opaque"_a = true, nb::rv_policy::take_ownership,
            "Build triangles into an acceleration structure. vertices: (N, 3) float positions; "
            "indices: triangle list (None: every 3 vertices form a triangle).")
        .def(
            "create_ray_scene",
            [](pvk::Renderer& r, std::uint32_t max_instances) {
                const auto& rt = r.ray_tracing();
                return new PyRayScene{rt, rt->create_scene(max_instances)};
            },
            "max_instances"_a = 1024, nb::rv_policy::take_ownership,
            "Create an empty scene with room for max_instances instances.");
}

}  // namespace pvkpy
