def can_build(env, platform):
    # The cutting is done with the Manifold library that the CSG module builds.
    env.module_add_dependencies("addestruct", ["csg"])
    return not env["disable_3d"] and not env["disable_physics_3d"]


def configure(env):
    pass


def get_doc_classes():
    return [
        "Fracture3D",
        "FractureData3D",
    ]


def get_doc_path():
    return "doc_classes"
