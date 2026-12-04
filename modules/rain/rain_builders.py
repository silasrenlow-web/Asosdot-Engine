"""Functions used to generate source files during build time"""

import os

import methods


def make_assets_header(target, source, env):
    # The rain and thunder sounds and the ripple frames (CC0 / CC-BY, see
    # assets/CREDITS.md), built into the engine so Rain3D needs no files.
    with methods.generated_wrapper(str(target[0])) as file:
        for src in map(str, source):
            buffer = methods.get_buffer(src)
            name = os.path.splitext(os.path.basename(src))[0]
            file.write(f"""inline constexpr int _rain_asset_{name}_size = {len(buffer)};
inline constexpr unsigned char _rain_asset_{name}[] = {{
{methods.format_buffer(buffer, 1)}
}};

""")
