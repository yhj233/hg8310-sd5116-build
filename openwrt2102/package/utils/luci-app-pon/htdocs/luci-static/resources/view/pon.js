'use strict';
'require view';
'require form';
'require fs';
'require ui';
'require uci';

return view.extend({
	load: function() {
		return Promise.all([
			uci.load('pon'),
			fs.exec('/usr/sbin/ponctl', ['status']).catch(function(err) {
				return { code: -1, stdout: '', stderr: (err && err.message) || String(err) };
			})
		]);
	},

	render: function(data) {
		var res = data[1], text = '';
		if (res)
			text = (res.stdout || '') + (res.stderr || '');

		var statusPre = E('pre', {
			'id': 'pon-status',
			'style': 'white-space:pre-wrap;font-size:12px;margin:0;padding:8px;border:1px solid #ddd;background:#f7f7f7'
		}, [text]);

		var refresh = function() {
			return fs.exec('/usr/sbin/ponctl', ['status']).then(function(r) {
				statusPre.textContent = (r.stdout || '') + (r.stderr || '');
			}).catch(function(err) {
				statusPre.textContent = 'ponctl status failed: ' + ((err && err.message) || err);
			});
		};

		var reinit = function() {
			ui.showModal(_('PON bring-up'), E('p', { 'class': 'spinning' },
				_('Running SerDes init + GPON MAC init (takes a few seconds)...')));
			return fs.exec('/usr/sbin/ponctl', ['reinit']).then(function(r) {
				ui.hideModal();
				var msg = ((r.stdout || '') + (r.stderr || '')).trim() || _('done');
				ui.addNotification(null, E('pre', { 'style': 'white-space:pre-wrap' }, [msg]),
					r.code === 0 ? 'info' : 'warning');
				return refresh();
			}).catch(function(err) {
				ui.hideModal();
				ui.addNotification(null, E('p', {}, ['reinit failed: ' + ((err && err.message) || err)]), 'danger');
			});
		};

		var statusSection = E('div', { 'class': 'cbi-section' }, [
			E('h3', {}, [_('PON status')]),
			E('div', { 'class': 'cbi-section-node' }, [
				statusPre,
				E('div', { 'class': 'cbi-page-actions', 'style': 'margin-top:8px;text-align:left' }, [
					E('button', {
						'class': 'btn cbi-button cbi-button-action',
						'click': ui.createHandlerFn(this, refresh)
					}, [_('Refresh status')]),
					' ',
					E('button', {
						'class': 'btn cbi-button cbi-button-action',
						'click': ui.createHandlerFn(this, reinit)
					}, [_('Re-run SerDes + MAC init')])
				])
			])
		]);

		var m = new form.Map('pon', _('PON'),
			_('GPON ONU settings for the HG8310 (SD5116 + SD5171 PON BOB). Registration values are stored in /etc/config/pon. PLOAM registration (O2-O5: SN, ranging, alloc-id, port-id) is implemented and can be run with "ponctl reg [secs]" over SSH; OMCI provisioning and LOID authentication are not implemented yet.'));

		var s = m.section(form.NamedSection, 'main', 'pon', _('ONU registration'));
		s.anonymous = true;

		var o = s.option(form.Flag, 'enabled', _('Enable PON bring-up at boot'));
		o.default = '1';
		o.rmempty = false;
		o.description = _('Runs MCU init, SerDes init and GPON MAC init from /etc/init.d/hg8310.');

		o = s.option(form.ListValue, 'sn_mode', _('Authentication mode'));
		o.value('sn', _('Serial number (SN)'));
		o.value('sn_password', _('SN + PLOAM password'));
		o.value('loid', _('LOID'));
		o.value('loid_password', _('LOID + password'));
		o.default = 'loid_password';

		o = s.option(form.Value, 'sn', _('GPON serial number'));
		o.depends('sn_mode', 'sn');
		o.depends('sn_mode', 'sn_password');
		o.placeholder = 'HWTC12345678';
		o.description = _('12 characters (4-char vendor ID + 8 hex digits, e.g. HWTC12345678) or 16 hex digits, as required by the OLT.');

		o = s.option(form.Value, 'password', _('PLOAM password'));
		o.depends('sn_mode', 'sn_password');
		o.password = true;
		o.description = _('PLOAM password configured on the OLT (at most 10 bytes). Only sent when the OLT sends Request_Password (message 0x09) after ranging. Leave empty for LOID authentication - LOID is carried in OMCI, not PLOAM.');

		o = s.option(form.Value, 'loid', _('LOID'));
		o.depends('sn_mode', 'loid');
		o.depends('sn_mode', 'loid_password');
		o.description = _('Logical ONU ID assigned by the ISP.');

		o = s.option(form.Value, 'loid_password', _('LOID password'));
		o.depends('sn_mode', 'loid_password');
		o.password = true;

		o = s.option(form.Flag, 'omci', _('Enable OMCI'));
		o.default = '1';
		o.description = _('Accept OLT provisioning through OMCI (stack not implemented yet).');

		o = s.option(form.Value, 'vlan', _('Internet VLAN'));
		o.datatype = 'range(0,4094)';
		o.default = '88';
		o.placeholder = '88';
		o.description = _('VLAN ID of the internet service (0 = untagged); kept for the future GEM/OMCI mapping.');

		o = s.option(form.ListValue, 'vlan_prio', _('VLAN 802.1p priority'));
		o.value('0', '0'); o.value('1', '1'); o.value('2', '2'); o.value('3', '3');
		o.value('4', '4'); o.value('5', '5'); o.value('6', '6'); o.value('7', '7');
		o.default = '0';
		o.description = _('802.1p priority of the internet VLAN (used when the OMCI/GEM mapping is implemented).');

		return m.render().then(L.bind(function(node) {
			node.insertBefore(statusSection, node.firstChild);
			return node;
		}, this));
	},

	handleSaveApply: function(ev, mode) {
		return this.handleSave(ev).then(function() {
			return fs.exec('/usr/sbin/ponctl', ['apply']).then(function(r) {
				var msg = ((r.stdout || '') + (r.stderr || '')).trim();
				if (msg)
					ui.addNotification(null, E('p', {}, [msg]), r.code === 0 ? 'info' : 'warning');
			}).catch(function() {});
		}).then(function() {
			return ui.changes.apply(mode == '0');
		});
	}
});
