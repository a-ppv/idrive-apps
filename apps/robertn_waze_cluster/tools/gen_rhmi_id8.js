// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
'use strict';
/**
 * Writes iDrive 8's RHMI description (uiDescriptions/ID8) from iDrive 7's
 * (uiDescriptions/ID7), so both pages keep the same containers, component
 * ids, names and cells, using iDrive 8's widgets:
 *
 *   main state    LT_State_Wide_List, without ParentState (iDrive 8 closes
 *                 a state's parent with it on BACK)
 *   Logs state    LT_State_ListTable, without ParentState, with the QR code
 *                 in its ContentPreview pane (LT_PreviewTable_QRCode,
 *                 type="preview", no properties) and the address in
 *                 LT_ScrollLabel so it wraps cleanly beside the QR code
 *   dropDownMenu  LT_Button_Dropdown; Show on with iDrive 8's two choices
 *                 (Cluster, and Cluster and HUD)
 *   checkBox      LT_Button_Checkbox
 *   slider        LT_Slider_LeftJustified_Fill_Steps
 *   button        LT_Button_1Row
 *   label         LT_Label_1Row and LT_Label_Header_1Row
 *
 * tools/test_page.js (WOC_PAGE_HMI=ID8) checks the result.
 *
 *   node tools/gen_rhmi_id8.js
 */
const fs = require('fs');
const path = require('path');

const PKG = path.join(__dirname, '..', JSON.parse(fs.readFileSync(path.join(__dirname, '..', 'mgu-app.json'), 'utf8')).tree);
const UI = path.join(PKG, 'rhmiData', 'uiDescriptions');
const HEADER = ['<?xml version="1.0" encoding="UTF-8"?>', '<!-- SPDX-License-Identifier: GPL-3.0-or-later -->',
    '<!-- Copyright (C) 2026 Robert Nisipeanu -->'];

const WIDGET_MAP = {
    LT_State_Wide: 'LT_State_Wide_List',
    LT_DropDownMenu_1Row_2Col3070: 'LT_Button_Dropdown',
    LT_CheckBox_1Row: 'LT_Button_Checkbox'
};
const QR_ID = '83';
const PREVIEW_GROUP_ID = 401;

function generate() {
    const xml7 = fs.readFileSync(path.join(UI, 'ID7', 'application.xml'), 'utf8');
    const ui7 = JSON.parse(fs.readFileSync(path.join(UI, 'ID7', 'uiDescription.json'), 'utf8'));
    const ui8 = { schemaVersion: ui7.schemaVersion, containers: {} };
    Object.keys(ui7.containers).forEach((cid) => {
        const c7 = ui7.containers[cid];
        const c8 = { type: c7.type, name: c7.name };
        if (cid === '2') {
            c8.properties = { Preview: { value: Number(QR_ID), type: 'UInt' } };
        }
        c8.components = {};
        Object.keys(c7.components).forEach((id) => {
            const comp = c7.components[id];
            if (cid === '2' && id === QR_ID) {
                c8.components[id] = { type: 'preview', name: comp.name, rows: [{}] };
            } else if (comp.name === 'wocShowOn') {
                /* iDrive 8's cluster always shows the map: Cluster, and Cluster and HUD */
                c8.components[id] = Object.assign({}, comp, { rows: [comp.rows[0], comp.rows[2]] });
            } else {
                c8.components[id] = comp;
            }
        });
        ui8.containers[cid] = c8;
    });
    /* the XML: iDrive 7's layout with iDrive 8's widgets, no ParentState;
     * Logs uses LT_State_ListTable with the QR code in ContentPreview
     * (LT_PreviewTable_QRCode) so it renders full-size beside the list. */
    const out = [];
    let inLogs = false;
    let skipQr = false;
    xml7.split('\n').forEach((line) => {
        if (/^<\?xml|^<!--/.test(line)) {
            return;
        }
        if (/<property id="9" value="\d+"\/>/.test(line)) {
            return;
        }
        if (/<container id="2"/.test(line)) {
            inLogs = true;
            out.push('    <container id="2" type="state" widget="LT_State_ListTable">');
            out.push(`        <property id="4" value="${QR_ID}"/>`);
            return;
        }
        if (inLogs && new RegExp(`<component id="${QR_ID}"`).test(line)) {
            skipQr = true;
            return;
        }
        if (skipQr) {
            if (/<\/component>/.test(line)) {
                skipQr = false;
            }
            return;
        }
        if (inLogs && /<\/container>/.test(line)) {
            out.push(`        <layoutGroup id="${PREVIEW_GROUP_ID}" name="ContentPreview">`,
                `            <component id="${QR_ID}" type="preview" widget="LT_PreviewTable_QRCode"/>`,
                '        </layoutGroup>');
            inLogs = false;
        }
        if (inLogs && /<component id="84"/.test(line)) {
            out.push('            <component id="84" type="label" widget="LT_ScrollLabel">');
            return;
        }
        out.push(line.replace(/widget="([^"]+)"/, (_, w) => `widget="${WIDGET_MAP[w] || w}"`));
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
