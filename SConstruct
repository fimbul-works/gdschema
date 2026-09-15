#!/usr/bin/env python
import os
import shutil
import glob

# Use cache for faster build times
cache_dir = os.path.abspath('build/scons_cache')
if not os.path.exists(cache_dir):
    os.makedirs(cache_dir, exist_ok=True)
os.environ['SCONS_CACHE'] = cache_dir

base_env = SConscript('ext/godot-cpp/SConstruct')

def get_library_name(env):
    platform = env.get('platform', 'unknown')
    target = env.get('target', 'unknown')
    arch = env.get('arch', 'unknown')

    debug_or_release = 'release' if target == 'template_release' else 'debug'

    if platform == 'windows':
        return f'libgdschema.windows.{debug_or_release}.{arch}.dll'
    elif platform in ['linux', 'android']:
        return f'libgdschema.{platform}.{debug_or_release}.{arch}.so'
    elif platform == 'macos':
        return f'libgdschema.{platform}.{debug_or_release}.dylib'
    elif platform == 'ios':
        simulator = '.simulator' if env.get('ios_simulator', False) else ''
        return f'libgdschema.ios.{debug_or_release}.{arch}{simulator}.a'
    else:
        print(f'Unsupported platform: {platform}')
        return f'libgdschema.{platform}.{debug_or_release}.{arch}'

def setup_build_env(base_env):
    env = base_env.Clone()

    platform = env.get('platform', '')
    is_debug = env.get('target', '') != 'template_release'
    arch = env.get('arch', 'x86_64')

    print(f"Building for {platform}, {'Debug' if is_debug else 'Release'}, {arch}")

    # ========== WINDOWS ==========
    if platform == 'windows':
        # C++ standard and exception handling
        env.Append(CCFLAGS=['/EHsc'])

        # Debug vs Release
        if is_debug:
            env.Append(CCFLAGS=['/Z7'])    # Debug info
        else:
            env.Append(CCFLAGS=[
                '/O2',    # Optimize for speed
                '/Oi',    # Intrinsic functions
            ])
            env.Append(CPPDEFINES=['NDEBUG'])

        # Architecture
        if arch == 'x86_32':
            env.Append(LINKFLAGS=['/MACHINE:X86'])
        else:
            env.Append(LINKFLAGS=['/MACHINE:X64'])

        env.Append(LINKFLAGS=['/IMPLIB:${TARGET.base}.lib'])

    # ========== UNIX-LIKE ==========
    else:
        env.Append(CCFLAGS=['-fexceptions'])

        if platform == 'macos':
            env.Append(CCFLAGS=['-mmacosx-version-min=10.15'])
            env.Append(LINKFLAGS=[
                '-mmacosx-version-min=10.15',
                '-Wl,-undefined,dynamic_lookup'
            ])

        if platform == 'linux':
          env.Append(CCFLAGS=['-fPIC'])
          env.Append(LINKFLAGS=["-Wl,-R,'$$ORIGIN'"])

        if is_debug:
            env.Append(CCFLAGS=['-O0', '-g'])
        else:
            env.Append(CCFLAGS=['-O3', '-ffast-math'])
            env.Append(CPPDEFINES=['NDEBUG'])

        # Architecture
        if arch == 'x86_32':
            env.Append(CCFLAGS=['-m32'])
            env.Append(LINKFLAGS=['-m32'])
        elif arch == 'x86_64':
            env.Append(CCFLAGS=['-m64'])
            env.Append(LINKFLAGS=['-m64'])

    # ========== COMMON ==========
    if is_debug:
        env.Append(CPPDEFINES=['GODOT_SCHEMA_DEBUG'])

    env.Append(CPPPATH=['src'])
    return env

def get_build_path(env):
    """Create a unique build path based on platform, target, and architecture"""
    platform = env.get('platform', 'unknown')
    target = env.get('target', 'unknown')
    arch = env.get('arch', 'unknown')

    # Create a unique directory name
    build_path = os.path.join('build', f"{platform}_{target}_{arch}")
    if platform == 'ios' and env.get('ios_simulator', False):
        build_path += '_simulator'
    return os.path.abspath(build_path)

def build_ios_xcframework(env, bin_dir):
    debug_or_release = 'release' if env['target'] == 'template_release' else 'debug'
    library_name = f'libgdschema.ios.{debug_or_release}'
    framework_dir = os.path.join(bin_dir, library_name + '.xcframework')
    device_name = library_name + '.arm64.a'
    simulator_name = library_name + '.universal.simulator.a'

    # Track every output so missing framework slices are regenerated as well.
    framework = env.Command(
        target=[
            os.path.join(framework_dir, 'Info.plist'),
            os.path.join(framework_dir, 'ios-arm64', device_name),
            os.path.join(framework_dir, 'ios-arm64_x86_64-simulator', simulator_name),
        ],
        source=[os.path.join(bin_dir, device_name), os.path.join(bin_dir, simulator_name)],
        action=[
            Delete(framework_dir),
            'xcodebuild -create-xcframework -library "${SOURCES[0].abspath}" '
            '-library "${SOURCES[1].abspath}" -output "${TARGETS[0].dir.abspath}"',
        ]
    )
    env.NoCache(framework)
    env.Clean(framework, framework_dir)
    env.Alias('ios_xcframework', framework)

def build_config(env, variant_dir):
    # Set up variant dir for our sources
    env.VariantDir(os.path.join(variant_dir, 'src'), 'src', duplicate=0)

    # Gather source files
    sources = Glob(os.path.join(variant_dir, 'src', '*.cpp'))
    sources += Glob(os.path.join(variant_dir, 'src', 'extension', '*.cpp'))
    sources += Glob(os.path.join(variant_dir, 'src', 'rule', '*.cpp'))
    sources += Glob(os.path.join(variant_dir, 'src', 'selector', '*.cpp'))
    sources += Glob(os.path.join(variant_dir, 'src', 'rule_factory', '*.cpp'))

    # Embed documentation
    if env["target"] in ["editor", "template_debug"]:
        try:
            doc_data = env.GodotCPPDocData("src/gen/doc_data.gen.cpp", source=Glob("doc_classes/*.xml"))
            sources.append(doc_data)
        except AttributeError:
            print("Not including class reference as we're targeting a pre-4.3 baseline.")

    # Set up output directories
    output_lib_dir = os.path.join(variant_dir, 'lib')
    if not os.path.exists(output_lib_dir):
        os.makedirs(output_lib_dir)

    env.Append(LIBPATH=[output_lib_dir])

    # Build the library
    platform = env.get('platform', '')
    builder = env.StaticLibrary if platform == 'ios' else env.SharedLibrary
    library = builder(
        target=os.path.join(output_lib_dir, get_library_name(env)),
        source=sources
    )

    # Install the built library to the bin directory
    bin_dir = os.path.join('project', 'addons', 'GDSchema', 'bin')
    if not os.path.exists(bin_dir):
        os.makedirs(bin_dir)

    # Handle platform-specific installation
    if platform == 'windows':
        # For Windows, install all generated files that match our library name pattern
        lib_base_name = get_library_name(env).replace('.dll', '')

        # Create a custom install action that uses glob at build time
        def install_windows_files(target, source, env):
            # Convert SCons File objects to strings and grab DLL
            lib_pattern_str = os.path.join(output_lib_dir, f"{lib_base_name}.dll")
            generated_files = glob.glob(lib_pattern_str)

            installed_files = []
            for file_path in generated_files:
                if os.path.exists(file_path):
                    dest_path = os.path.join(bin_dir, os.path.basename(file_path))
                    shutil.copy2(file_path, dest_path)
                    installed_files.append(dest_path)
                    print(f"Installed: {dest_path}")
                else:
                    print(f"Warning: {file_path} not found, skipping")
            return None

        # Create a dummy target for the install action
        install_target = os.path.join(bin_dir, get_library_name(env))
        installed_lib = env.Command(install_target, library, install_windows_files)
    elif platform == 'ios':
        # Include godot-cpp in each slice so the framework is self-contained.
        installed_lib = env.Command(
            os.path.join(bin_dir, get_library_name(env)),
            library + env['LIBS'],
            'xcrun libtool -static -o $TARGET $SOURCES'
        )
        build_ios_xcframework(env, bin_dir)
    else:
        # For non-Windows platforms, use the standard install
        installed_lib = env.Install(bin_dir, library)

    env.Alias('install', installed_lib)
    return library, installed_lib

# Setup the build environment
env = setup_build_env(base_env)

# Establish the variant directory based on platform, target, and architecture
variant_dir = get_build_path(env)
if not os.path.exists(variant_dir):
    os.makedirs(variant_dir)

# OBJPREFIX places object files in the variant directory
env['OBJPREFIX'] = os.path.join(variant_dir, '')

target = build_config(env, variant_dir)

Default(target)
