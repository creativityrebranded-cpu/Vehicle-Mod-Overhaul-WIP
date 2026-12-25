"""Validate a FOMOD ZIP, its optional conversion patch and all feature choices.

This evaluates the XML subset emitted by package_fomod, independently of its
generator. It does not claim to replace a visual install in Vortex/MO2.
"""
import argparse
import configparser
import itertools
import json
from pathlib import Path, PurePosixPath
import xml.etree.ElementTree as ET
import zipfile
import re
from package_fomod import masters, DLL, PILOTS, PATCH, CITY, CITY_DLL, ROUTE_GUIDE, RETIRED, PROFILE, ALWAYS_ON, FIXED_FEATURES, ROUTES, ROUTE_FILES, TRAFFIC_DIR, COLD_START_ONLY, MODULAR_CHOICES, BINDINGS_PRESETS


def dependencies_match(node, states):
    values = []
    for child in node:
        if child.tag == 'fileDependency':
            values.append(states.get(child.get('file').casefold(), 'Missing') == child.get('state'))
        elif child.tag == 'dependencies':
            values.append(dependencies_match(child, states))
        else:
            raise AssertionError('Unhandled dependency: '+child.tag)
    return any(values) if node.get('operator', 'And') == 'Or' else all(values)


def option_type(plugin, states):
    fixed = plugin.find('typeDescriptor/type')
    if fixed is not None:
        return fixed.get('name')
    dynamic = plugin.find('typeDescriptor/dependencyType')
    for pattern in dynamic.findall('patterns/pattern'):
        if dependencies_match(pattern.find('dependencies'), states):
            return pattern.find('type').get('name')
    return dynamic.find('defaultType').get('name')


def verify(path, schema=None):
    checks = 0
    def check(value, label):
        nonlocal checks
        checks += 1
        if not value:
            raise AssertionError(label)
    with zipfile.ZipFile(path) as archive:
        check(archive.testzip() is None, 'ZIP integrity')
        names = archive.namelist()
        check(len(names) == len(set(n.casefold() for n in names)), 'No case-insensitive archive collisions')
        for name in ('fomod/ModuleConfig.xml', 'fomod/info.xml'):
            raw = archive.read(name)
            check(not raw.lstrip().startswith(b'<?xml'), 'No declaration that conflicts with Vortex string re-encoding: '+name)
            check(not raw.startswith(b'\xef\xbb\xbf') and b'\0' not in raw, 'Plain UTF-8 XML without BOM/NUL: '+name)
        root = ET.fromstring(archive.read('fomod/ModuleConfig.xml'))
        check(root.find('moduleDependencies') is None, 'Core never depends on manager enumeration of the base-game master')
        check(not any(d.get('file','').casefold() == 'starfield.esm' for d in root.findall('.//fileDependency')),
              'Implicit base-game master cannot reject core or disable addons')
        check(ET.fromstring(archive.read('fomod/info.xml')).findtext('Name') == 'Flying Vehicle Overhaul', 'Installer metadata')
        images = [root.find('moduleImage')] + root.findall('.//plugin/image')
        check(images[0] is not None and images[0].get('showImage') == 'true', 'Installer has a header image')
        for image in images:
            name = image.get('path').replace(chr(92), '/')
            check(name in names and archive.read(name)[:8] == b'\x89PNG\r\n\x1a\n', 'Every installer image is a PNG in the archive: '+name)
        if schema:
            from lxml import etree
            tree = etree.parse(str(schema))
            for item in tree.iter():
                if 'type' in item.attrib:
                    item.set('type', item.get('type').strip())
            etree.XMLSchema(tree).assertValid(etree.fromstring(archive.read('fomod/ModuleConfig.xml')))
            check(True, 'Official schema validation')
        required = {x.get('destination'): x.get('source') for x in root.findall('requiredInstallFiles/file')}
        check(set(required) == {'Docs/FlyingVehicleOverhaul-INSTALL.txt'}, 'Only install guide is unconditionally required')
        steps = root.findall('installSteps/installStep')
        check([p.get('name') for p in steps] == ['Edition', 'Modules, Controls & Addons', 'City traffic routes'],
              'Modular 3-page installer (Edition, Modules/Controls/Addons, City traffic routes)')
        edition_step, addons_step, routes_step = steps
        edition_group = edition_step.find("optionalFileGroups/group[@name='Choose edition']")
        check(edition_group is not None and edition_group.get('type') == 'SelectExactlyOne', 'Edition choice is mutually exclusive')
        edition_plugins = edition_group.findall('plugins/plugin')
        check([p.get('name') for p in edition_plugins] == ['Full / Modular Edition', 'Lite Edition (Player Flight Only)'],
              'Full/Modular and Lite editions offered on Page 1')
        full_plugin, lite_plugin = edition_plugins
        check(full_plugin.find('typeDescriptor/type').get('name') == 'Recommended', 'Full Edition recommended by default')
        check(lite_plugin.find('typeDescriptor/type').get('name') == 'Optional', 'Lite Edition optional')
        check({f.get('destination'): f.get('source') for f in full_plugin.findall('files/file')} ==
              {DLL: '00 Core/'+DLL, PILOTS: '00 Core/'+PILOTS}, 'Full installs core DLL and pilots ESM')
        check({f.get('destination'): f.get('source') for f in lite_plugin.findall('files/file')} ==
              {DLL: '01 Lite/'+DLL}, 'Lite installs only the Lite DLL')
        check(full_plugin.find('conditionFlags/flag').attrib == {'name': 'edition'} and full_plugin.findtext('conditionFlags/flag') == 'Full', 'Full sets edition=Full')
        check(lite_plugin.find('conditionFlags/flag').attrib == {'name': 'edition'} and lite_plugin.findtext('conditionFlags/flag') == 'Lite', 'Lite sets edition=Lite')
        check(addons_step.find('visible/flagDependency').attrib == {'flag': 'edition', 'value': 'Full'}, 'Lite skips Optional addons page')
        check([d.attrib for d in routes_step.findall('visible/flagDependency')] ==
              [{'flag': 'edition', 'value': 'Full'}, {'flag': 'city_traffic', 'value': 'Yes'}],
              'City traffic routes page requires Full Edition and Traffic Addon')
        plugins = root.findall('installSteps/installStep/optionalFileGroups/group/plugins/plugin')
        optional = [p for p in plugins if p.find('typeDescriptor/dependencyType') is not None]
        check(len(optional) == 2, 'Placements and conversion patch are gated by their masters')
        addon_groups = [g for g in root.findall('installSteps/installStep/optionalFileGroups/group')
                        if g.get('type') == 'SelectAny']
        check([g.get('name') for g in addon_groups] == ['Core modules', 'Optional addons', 'Routes'],
              'Core modules, Optional addons, and Routes groups')
        mod_plugins = addon_groups[0].findall('plugins/plugin')
        check([p.get('name') for p in mod_plugins] == [label for _, label, _, _, _ in MODULAR_CHOICES],
              'Modular core choices in order')
        ctrl_group = addons_step.find("optionalFileGroups/group[@name='Controls and keybinds']")
        check(ctrl_group is not None and ctrl_group.get('type') == 'SelectExactlyOne', 'Controls preset group present')
        check([p.get('name') for p in ctrl_group.findall('plugins/plugin')] == [label for _, label, _, _ in BINDINGS_PRESETS],
              'Controls presets in order')
        addon_plugins = addon_groups[1].findall('plugins/plugin')
        check([p.get('name') for p in addon_plugins] == ['Traffic Addon', 'City Placements', 'Parked Vehicles conversion patch'],
              'Addon option names')
        traffic, city, patch = addon_plugins
        check(optional == [city, patch], 'Only placements and the patch carry master gates')
        check(traffic.find('typeDescriptor/type').get('name') == 'Recommended', 'City traffic needs only the core and is pre-ticked')
        check({f.get('destination') for f in traffic.findall('files/file')} == {CITY_DLL, ROUTE_GUIDE},
              'City traffic installs its DLL and the route guide; routes come from the route page')
        check(traffic.find('conditionFlags/flag').attrib == {'name': 'city_traffic'} and traffic.findtext('conditionFlags/flag') == 'Yes', 'City traffic sets its flag')
        check({f.get('destination') for f in city.findall('files/file')} == {CITY}, 'Placements install only their ESM')
        check(patch.find('files/file').get('destination') == PATCH, 'Only Parked Vehicles is offered')
        referenced = set(required.values())
        for file in root.findall('.//file'):
            source, dest = file.get('source'), file.get('destination')
            check(source in names, 'Every installer source exists: '+str(source))
            check(not PurePosixPath(dest).is_absolute() and '..' not in PurePosixPath(dest).parts, 'Destination stays inside Data')
            check(file.get('alwaysInstall', 'false') == 'false' and file.get('installIfUsable', 'false') == 'false', 'No checkbox bypass')
            referenced.add(source)
        payload = {n for n in names if n.startswith(('00 Core/', '01 Lite/', '10 City Placements/', '11 Route Traffic/', '20 Parked Vehicles Patch/', '30 Feature Setup/', '35 Controls/', '40 Features/'))}
        check(set(ROUTE_FILES)=={TRAFFIC_DIR+n for _,_,_,files in ROUTES for n in files},'Route list consistent')
        check(not any(n.startswith('10 Extra Vehicles/') for n in names), 'No overlapping old city placement folder')
        check(payload == referenced, 'All payload files have one explicit install mapping')
        check(not any(n.casefold().endswith(x) for n in names for x in
                      ('fvo_scheduledtraffic.esm', 'fvo_roadtrafficpool.esm', 'galactichighwaynetwork.esm', 'vehicles - real.esm')
                      + tuple(r.casefold() for r in RETIRED)), 'Removed content not reintroduced')
        features=json.loads(archive.read('fomod/features.json'))
        check(len(features)==20 and len({f['id'] for f in features})==20,'Complete runtime profile has 20 distinct keys')
        route_plugins=routes_step.findall("optionalFileGroups/group[@name='Routes']/plugins/plugin")
        check([p.get('name') for p in route_plugins]==[label for _,label,_,_ in ROUTES],'One choice per route, in order')
        for (key,_,_,_),plugin in zip(ROUTES,route_plugins):
            check(plugin.find('files') is None and plugin.findtext('conditionFlags/flag')=='Yes' and plugin.find('conditionFlags/flag').get('name')=='route_'+key,'Route choice only sets its flag')
            check(plugin.find('typeDescriptor/type').get('name')=='Recommended','Every route pre-ticked')
        patterns=root.findall('conditionalFileInstalls/patterns/pattern')
        check(len(patterns)==1 + 2*len(MODULAR_CHOICES) + len(ROUTES),'Conditional installs cover fixed features, modular checkboxes, and city routes')
        for key,label,_,files in ROUTES:
            match=[p for p in patterns if {(d.get('flag'),d.get('value')) for d in p.findall('dependencies/flagDependency')}=={('edition','Full'),('city_traffic','Yes'),('route_'+key,'Yes')}]
            check(len(match)==1 and match[0].find('dependencies').get('operator')=='And','Route installs need Full Edition, City Traffic and the route: '+label)
            expected={TRAFFIC_DIR+n:f'11 Route Traffic/Flying/{n}' for n in files}
            got={f.get('destination'):f.get('source') for f in match[0].findall('files/file')}
            check(got==expected,'Route files: '+label)
            for name in expected:
                data=archive.read(expected[name]).decode('utf-8')
                found=re.findall(r'(?m)^\s*start_on_route\s*=\s*(\d+)',data)
                if name[len(TRAFFIC_DIR):] in COLD_START_ONLY:check(not found,'Cold-start spots file has no route rule')
                else:check(len(found)==1 and int(found[0])>0,'Active route keeps its cold start: '+name)
        check(all(not f['default'] for f in features if f['id'] in ('PhysicalVtol','PhysicalAi','FreeRoll')),'Physical flight and free roll remain off by default')
        check(not next(f for f in features if f['id']=='Placement')['default'],'Retired randomizer compatibility key fixed off')
        core_files = {f.get('destination'): f.get('source') for f in full_plugin.findall('files/file')}
        core = masters(archive.read(core_files[PILOTS]))
        check(core == ['Starfield.esm'], 'Core pilot plugin depends only on Starfield.esm')
        declared = masters(archive.read(patch.find('files/file').get('source')))
        check(declared == ['Starfield.esm', 'sfbgs00d.esm', 'Vehicles.esm', 'SFBGS004.esm', 'SFBGS047.esm', 'sfbgs019.esm'],
              'Patch has the reviewed vehicle-content masters')
        gates = patch.findall('typeDescriptor/dependencyType/patterns/pattern')[-1]
        check([d.get('file') for d in gates.findall('dependencies/fileDependency')] ==
              [m for m in declared if m.casefold() != 'starfield.esm'], 'Gates match actual non-base masters')
        city_masters = masters(archive.read(city.find('files/file').get('source')))
        check(city_masters == ['Starfield.esm', 'SFBGS004.esm'], 'City Placements uses the base-game vehicle masters')
        city_gates = city.findall('typeDescriptor/dependencyType/patterns/pattern')[-1]
        check([d.get('file') for d in city_gates.findall('dependencies/fileDependency')] == ['SFBGS004.esm'], 'City gates match its non-base master')
        combinations = 0
        keys = [m.casefold() for m in declared] + ['vehicles - real.esm']
        for values in itertools.product(('Missing', 'Inactive', 'Active'), repeat=len(keys)):
            states = dict(zip(keys, values))
            usable = all(states[m.casefold()] == 'Active' for m in declared if m.casefold() != 'starfield.esm')
            usable = usable and states['vehicles - real.esm'] == 'Missing'
            kind = option_type(patch, states)
            check(kind == ('Optional' if usable else 'NotUsable'), 'Dependencies and legacy conflict gate patch without preselecting')
            for selected in (False, True):
                plan = dict(required)
                if selected and kind == 'Optional':
                    plan[PATCH] = patch.find('files/file').get('source')
                check((PATCH in plan) == (selected and usable), 'Only a selected usable patch deploys')
                check(set(required) <= set(plan), 'Core always installs')
                combinations += 1
        # Independently exhaust city dependencies/conflicts and all four addon
        # choices. A blocked city option must never block the conversion or core.
        city_keys = ['starfield.esm', 'sfbgs004.esm', 'fvo_citytraffic.esm', 'flyingvehicleoverhaul - placements.esm']
        for values in itertools.product(('Missing','Inactive','Active'), repeat=len(city_keys)):
            states = {m.casefold():'Active' for m in declared}
            states.update(dict(zip(city_keys,values)))
            usable = states['sfbgs004.esm']=='Active' and all(states[k]=='Missing' for k in city_keys[2:])
            check(option_type(city,states)==('Recommended' if usable else 'NotUsable'),'City masters/conflicts gate the pre-ticked option')
            for city_selected,patch_selected,traffic_selected in itertools.product((False,True), repeat=3):
                plan=dict(required)
                for selected,option in ((city_selected,city),(patch_selected,patch)):
                    if selected and option_type(option,states) in ('Optional','Recommended'):
                        for f in option.findall('files/file'):
                            plan[f.get('destination')]=f.get('source')
                if traffic_selected:
                    for f in traffic.findall('files/file'):
                        plan[f.get('destination')]=f.get('source')
                check((CITY in plan)==(city_selected and usable),'Only selected usable city placements install')
                check((CITY_DLL in plan)==traffic_selected,'City traffic installs exactly when chosen, independent of placements')
                check((CITY_DLL in plan)==(ROUTE_GUIDE in plan),'City traffic DLL and guide are atomic')
                check((PATCH in plan)==(patch_selected and states['sfbgs004.esm']=='Active'),'City conflicts do not block conversion patch')
                check(set(required)<=set(plan),'Core always installs with either addon')
                combinations+=1
        check({n for n in names if n.casefold().endswith('.esm')} ==
              {'00 Core/'+PILOTS, '20 Parked Vehicles Patch/'+PATCH, '10 City Placements/'+CITY}, 'Only pilots, City Placements and conversion ESMs shipped')
        result = {'passed': True, 'checks': checks, 'profile_choice_combinations': combinations,
                  'masters': {PILOTS: core, PATCH: declared, CITY: city_masters},
                  'schema_validated': bool(schema), 'manager_ui_tested': False}
        print(json.dumps(result, indent=2))
        return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('archive', type=Path)
    parser.add_argument('--schema', type=Path)
    parser.add_argument('--report', type=Path)
    args = parser.parse_args()
    result = verify(args.archive, args.schema)
    if args.report:
        args.report.write_text(json.dumps(result, indent=2)+'\n')
