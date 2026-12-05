// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
'use strict';
/**
 * Writes iDrive 8's RHMI description (uiDescriptions/ID8) from iDrive 7's
 * (uiDescriptions/ID7), so both pages keep the same containers, component
 * ids and names, with the widgets Hmi8 has (those the Store's iDrive 8
 * pages use):
 *
 *   state         LT_State_Wide_List, without a ParentState (Hmi8 closes a
 *                 state's parent with it on BACK)
 *   label         LT_ScrollLabel (Text); the QR code's label, a label with
 *                 no widget
 *   button        LT_Button_MediaEntry_1Row (PrimaryText)
 *   checkBox      the same button, its tick in FrequencyText (the narrow
 *                 column before the text)
 *   dropDownMenu  the same button, `Show on: <choice>` in PrimaryText; a
 *                 press takes the next choice
 *   slider        the same button, the size in PrimaryText; a press takes
 *                 the next step
 *
 * and the hidden label wocHmiID8, by which the app knows these widgets
 * (src/robertn_waze_cluster.js). tools/test_page.js checks the result.
 *
 *   node tools/gen_rhmi_id8.js
 */
const fs = require('fs');
const path = require('path');

const PKG = path.join(__dirname, '..', JSON.parse(fs.readFileSync(path.join(__dirname, '..', 'mgu-app.json'), 'utf8')).tree);
const UI = path.join(PKG, 'rhmiData', 'uiDescriptions');
const MARKER = { id: 70, name: 'wocHmiID8' };
const HEADER = ['<?xml version="1.0" encoding="UTF-8"?>', '<!-- SPDX-License-Identifier: GPL-3.0-or-later -->',
    '<!-- Copyright (C) 2026 Robert Nisipeanu -->'];

const MEDIA = (primary, freq) => ({
    PrimaryText: primary, FrequencyText: { value: '', type: 'Text' }, FrequencyVisible: { value: freq, type: 'Bool' },
    IconVisible: { value: false, type: 'Bool' }, ProgressVisible: { value: false, type: 'Bool' }, IsPlaying: { value: false, type: 'Bool' }
});

/* iDrive 8's widget, type and row cells for an iDrive 7 component. */
function convert(c) {
    const row = (c.rows && c.rows[0]) || {};
    const text = row.Text || row.TextDescription || (c.cells && c.cells.HeaderText) || { value: '', type: 'Text' };
    switch (c.type) {
    case 'title':
        return { type: 'title', widget: null, rows: c.rows };
    case 'label':
        return row.Text ? { type: 'label', widget: 'LT_ScrollLabel', rows: [{ Text: row.Text }] } : { type: 'label', widget: null, rows: c.rows || [] };
    case 'button':
    case 'dropDownMenu':
    case 'slider':
        return { type: 'button', widget: 'LT_Button_MediaEntry_1Row', rows: [MEDIA(text, false)] };
    case 'checkBox':
        return { type: 'button', widget: 'LT_Button_MediaEntry_1Row', rows: [MEDIA(text, true)] };
    default:
        throw new Error(`${c.name}: no iDrive 8 widget for ${c.type}`);
    }
}

function generate() {
    const xml7 = fs.readFileSync(path.join(UI, 'ID7', 'application.xml'), 'utf8');
    const ui7 = JSON.parse(fs.readFileSync(path.join(UI, 'ID7', 'uiDescription.json'), 'utf8'));
    const ui8 = { schemaVersion: ui7.schemaVersion, containers: {} };
    const widgets = {};
    Object.keys(ui7.containers).forEach((cid) => {
        const c7 = ui7.containers[cid];
        const c8 = { type: c7.type, name: c7.name, components: {} };
        Object.keys(c7.components).forEach((id) => {
            const comp = c7.components[id], w = convert(comp);
            widgets[id] = w;
            c8.components[id] = { type: w.type, name: comp.name, properties: comp.properties, rows: w.rows };
        });
        if (cid === '1') {
            widgets[MARKER.id] = { type: 'label', widget: 'LT_ScrollLabel' };
            c8.components[MARKER.id] = { type: 'label', name: MARKER.name,
                properties: { Visible: { value: 0, type: 'UInt' }, Focusable: { value: 0, type: 'UInt' } }, rows: [{ Text: { value: '', type: 'Text' } }] };
        }
        ui8.containers[cid] = c8;
    });
    /* the XML: iDrive 7's layout with iDrive 8's widgets */
    const out = [];
    let marker = false;
    xml7.split('\n').forEach((line) => {
        if (/^<\?xml|^<!--/.test(line)) {
            return;
        }
        let m = /^(\s*)<container id="(\d+)" type="state" widget="[^"]*">$/.exec(line);
        if (m) {
            out.push(`${m[1]}<container id="${m[2]}" type="state" widget="LT_State_Wide_List">`);
            return;
        }
        if (/<property id="9" value="\d+"\/>/.test(line)) {
            return;
        }
        m = /^(\s*)<component id="(\d+)" type="[^"]*"(?: widget="[^"]*")?>$/.exec(line);
        if (m) {
            const w = widgets[m[2]];
            out.push(`${m[1]}<component id="${m[2]}" type="${w.type}"${w.widget ? ` widget="${w.widget}"` : ''}>`);
            return;
        }
        if (!marker && /^\s*<\/layoutGroup>$/.test(line) && out.some((l) => /<layoutGroup id="200"/.test(l))) {
            marker = true;
            out.push(`            <component id="${MARKER.id}" type="label" widget="LT_ScrollLabel">`,
                '                <property id="2" value="0"/>', '                <property id="3" value="0"/>', '            </component>');
        }
        out.push(line);
    });
    return { xml: HEADER.concat(out).join('\n'), ui: `${JSON.stringify(ui8, null, 2)}\n` };
}

function write() {
    const g = generate();
    fs.mkdirSync(path.join(UI, 'ID8'), { recursive: true });
    fs.writeFileSync(path.join(UI, 'ID8', 'application.xml'), g.xml);
    fs.writeFileSync(path.join(UI, 'ID8', 'uiDescription.json'), g.ui);
}

module.exports = { generate, write };

if (require.main === module) {
    write();
}
