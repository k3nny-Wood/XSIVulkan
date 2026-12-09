"""Builds dist\\XsiVulkanViewport-<version>.xsiaddon (to share), then installs it into an empty user folder to check it.
    python tools\\package.py
The add-on is built into build\\package, so a running Softimage that uses the workgroup folder is not disturbed."""
import os
import re
import shutil
import subprocess
import sys
import tempfile

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
softimage = os.environ.get('XSI_BIN', r'C:\Program Files\Autodesk\Softimage 2015 SP2\Application\bin')

source = open(os.path.join(root, 'src', 'plugin.cpp'), encoding='utf-8').read()
version = '%s.%s' % re.search(r'PutVersion\((\d+), (\d+)\)', source).groups()
label = re.search(r'kBuildLabel = "([0-9.]+)"', source)
if label:
    version = label.group(1)   # a release with a patch number (Softimage itself keeps only major.minor)

# only the built add-on and its note go in: never the files a used add-on collects (settings, logs, old builds)
addon = os.path.join(root, 'build', 'package', 'XsiVulkanViewport')
shutil.rmtree(addon, ignore_errors=True)
plugins = os.path.join(addon, 'Application', 'Plugins')
os.makedirs(plugins)
env = dict(os.environ, PLUGDIR=plugins, CRT='/MT')   # (the Microsoft runtime is built into the add-on: nothing to install)
if subprocess.run(['cmd', '/c', os.path.join(root, 'build.bat')], env=env, cwd=root).returncode:
    sys.exit('the build failed')
for name in os.listdir(plugins):
    if not name.lower().endswith('.dll'):   # the link step's leftovers
        os.remove(os.path.join(plugins, name))
shutil.copy(os.path.join(root, 'tools', 'addon_readme.txt'), os.path.join(addon, 'README.txt'))

dist = os.path.join(root, 'dist')
os.makedirs(dist, exist_ok=True)
package = os.path.join(dist, 'XsiVulkanViewport-%s.xsiaddon' % version)
if os.path.exists(package):
    os.remove(package)

work = tempfile.mkdtemp(prefix='xsiaddon_')


def batch(home, lines):
    """Runs VBScript lines in xsibatch with `home` as user folder; returns what they wrote with Say."""
    os.makedirs(home, exist_ok=True)
    out = os.path.join(work, 'out.txt')
    script = os.path.join(work, 'run.vbs')
    with open(script, 'w') as f:
        f.write('Set o = CreateObject("Scripting.FileSystemObject").CreateTextFile("%s", True)\n'
                'Sub Say(t)\n    o.WriteLine t\nEnd Sub\n%s\no.Close\n' % (out, lines))
    bat = os.path.join(work, 'run.bat')
    with open(bat, 'w') as f:
        f.write('@echo off\ncall "%s\\setenv.bat"\nset XSI_USERHOME=%s\n"%s\\XSIBatch.exe" -script "%s"\n'   # (with -processing the add-on commands are missing)
                % (softimage, home, softimage, script))
    subprocess.run(['cmd', '/c', bat], capture_output=True, timeout=300, cwd=work)
    text = open(out, errors='replace').read() if os.path.exists(out) else ''
    if os.path.exists(out):
        os.remove(out)
    return text


# Softimage's PackageAddon command needs its window (a progress bar), so the same steps are taken here directly
lines = ['Set a = Application.CreateAddon()']
for folder, _, names in os.walk(addon):
    for name in names:
        inside = folder[len(addon):]   # "" or "\Application\Plugins"
        lines.append('a.AddOtherItem "%s", "%s"' % (os.path.join(folder, name), inside))
lines += ['a.DefaultInstallationPath = siUserAddonPath',
          'a.SubDirectory = "XsiVulkanViewport"',
          'a.SetAddonDetail "Name", "XSI Vulkan Viewport"',
          'a.SetAddonDetail "Description", "A Vulkan realtime view for Softimage 2015: Realtime Shaders > XsiVulkan."',
          'a.SetAddonDetail "URL", "https://github.com/k3nny-Wood/XSIVulkan"',
          'a.Save "%s"' % package]
batch(os.path.join(work, 'pack'), '\n'.join(lines))
if not os.path.exists(package):
    sys.exit('Softimage did not write the package')
home = os.path.join(work, 'install')
batch(home, 'Application.InstallAddon "%s"' % package)
installed = [os.path.relpath(os.path.join(d, n), home) for d, _, names in os.walk(os.path.join(home, 'Addons')) for n in names]
print('installed files:', installed)
# a new start must load it and offer its commands
said = batch(home, 'For Each p In Application.Plugins\n    If p.Name = "XsiVulkanViewport" Then Say "loaded " & p.Loaded & " " & p.Major & "." & p.Minor\nNext\n'
                   'Set c = Application.Commands("XsiVkStats")\nSay "command " & c.Name')
print(said)
shutil.rmtree(work, ignore_errors=True)
ok = 'loaded True' in said and 'command XsiVkStats' in said
print(('Package ready: %s (%d bytes)' % (package, os.path.getsize(package))) if ok else 'The installed package did not load')
sys.exit(0 if ok else 1)
