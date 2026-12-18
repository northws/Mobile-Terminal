//! Qt 5 Wayland uses zwp_text_input_v2. Unlike v3, enable is per surface
//! and can precede enter. Only the focused surface may receive Android text.
use super::*;
use smithay::utils::SERIAL_COUNTER;
mod protocol {
    use wayland_server;
    use wayland_server::protocol::*;
    mod __interfaces {
        use wayland_server::backend as wayland_backend;
        use wayland_server::protocol::__interfaces::*;
        wayland_scanner::generate_interfaces!("protocols/text-input-unstable-v2.xml");
    }
    use self::__interfaces::*;
    wayland_scanner::generate_server_code!("protocols/text-input-unstable-v2.xml");
}
use protocol::zwp_text_input_manager_v2::{self as manager, ZwpTextInputManagerV2 as Manager};
use protocol::zwp_text_input_v2::{Request, ZwpTextInputV2 as ResourceV2};

pub(crate) fn register(dh: &DisplayHandle) {
    dh.create_global::<TawcState, Manager, ()>(1, ());
}

pub(super) struct Input {
    resource: ResourceV2,
    enabled: Vec<WlSurface>,
    serial: u32,
    editor: InstanceState,
}

impl TextInputState {
    pub(super) fn v2_active(&self) -> Option<usize> {
        let focus = self.focused_surface.as_ref()?;
        self.legacy
            .iter()
            .rposition(|i| i.resource.is_alive() && i.enabled.contains(focus))
    }
}

impl Input {
    pub(super) fn alive(&mut self) -> bool {
        self.enabled.retain(|s| s.is_alive());
        self.resource.is_alive()
    }
    pub(super) fn enter(&mut self, surface: &WlSurface) {
        if self.resource.id().same_client_as(&surface.id()) {
            self.serial = SERIAL_COUNTER.next_serial().into();
            self.resource.enter(self.serial, surface);
        }
    }
    fn reset(&mut self) {
        if self.editor.current_preedit.take().is_some() {
            self.resource.preedit_string(String::new(), String::new());
        }
        self.editor = InstanceState::default();
    }
    pub(super) fn leave(&mut self, surface: &WlSurface) {
        if self.resource.id().same_client_as(&surface.id()) {
            self.reset();
            if surface.is_alive() {
                self.resource
                    .leave(SERIAL_COUNTER.next_serial().into(), surface);
            }
        }
    }
    pub(super) fn send(&mut self, event: TextInputEvent) {
        use TextInputEvent::*;
        let ti = &self.resource;
        match &event {
            CommitString {
                delete_before,
                delete_after,
                ..
            }
            | SetPreeditString {
                delete_before,
                delete_after,
                ..
            } => {
                let (before, after) = utf16_units_to_bytes(
                    self.editor.surrounding.as_ref(),
                    *delete_before,
                    *delete_after,
                );
                if before != 0 || after != 0 {
                    ti.delete_surrounding_text(before, after);
                }
            }
            _ => {}
        }
        match event {
            CommitString { text, .. } => {
                self.editor.current_preedit = None;
                ti.commit_string(text);
            }
            SetPreeditString { text, .. } => {
                ti.preedit_cursor(text.len() as i32);
                self.editor.current_preedit = (!text.is_empty()).then(|| text.clone());
                ti.preedit_string(text, String::new());
            }
            FinishComposingText => {
                if let Some(text) = self.editor.current_preedit.take() {
                    ti.commit_string(text);
                }
            }
            _ => unreachable!("key events are dispatched via wl_keyboard"),
        }
    }
}

impl GlobalDispatch<Manager, ()> for TawcState {
    fn bind(
        _: &mut Self,
        _: &DisplayHandle,
        _: &Client,
        resource: New<Manager>,
        _: &(),
        init: &mut DataInit<'_, Self>,
    ) {
        init.init(resource, ());
    }
}
impl Dispatch<Manager, ()> for TawcState {
    fn request(
        state: &mut Self,
        _: &Client,
        _: &Manager,
        req: manager::Request,
        _: &(),
        _: &DisplayHandle,
        init: &mut DataInit<'_, Self>,
    ) {
        if let manager::Request::GetTextInput { id, .. } = req {
            let mut input = Input {
                resource: init.init(id, ()),
                serial: 0,
                enabled: Vec::new(),
                editor: InstanceState::default(),
            };
            let text = &mut state.text_input_state;
            if let Some(surface) = text.focused_surface.as_ref() {
                input.enter(surface);
            }
            text.legacy.push(input);
        }
    }
}
impl Dispatch<ResourceV2, ()> for TawcState {
    fn request(
        state: &mut Self,
        _: &Client,
        ti: &ResourceV2,
        req: Request,
        _: &(),
        _: &DisplayHandle,
        _: &mut DataInit<'_, Self>,
    ) {
        let t = &mut state.text_input_state;
        let Some(i) = t.legacy.iter().position(|v| v.resource == *ti) else {
            return;
        };
        let focus = t.focused_surface.as_ref();
        let host = focus.and_then(|s| state.desktop.host_for_surface(s));
        let active = t.v2_active() == Some(i) && !t.focused_instance_enabled();
        let v = &mut t.legacy[i];
        match req {
            Request::Enable { surface } => {
                if !v.enabled.contains(&surface) {
                    v.enabled.push(surface);
                }
            }
            Request::Disable { surface } => {
                v.enabled.retain(|s| *s != surface);
                if focus == Some(&surface) {
                    v.reset();
                }
            }
            Request::Destroy => {
                t.legacy.remove(i);
            }
            _ if !active => return,
            Request::ShowInputPanel => {
                if let Some(id) = &host {
                    show_keyboard(id);
                }
            }
            Request::HideInputPanel => {
                if let Some(id) = &host {
                    hide_keyboard(id);
                }
            }
            Request::SetSurroundingText {
                text,
                cursor,
                anchor,
            } => {
                let (cursor, anchor) = (cursor as usize, anchor as usize);
                v.editor.pending_surrounding = (text.is_char_boundary(cursor)
                    && text.is_char_boundary(anchor))
                .then_some(SurroundingText {
                    text,
                    cursor,
                    anchor,
                });
            }
            Request::SetContentType { hint, purpose } => {
                v.editor.pending_content_hint = hint.into();
                // v3 inserted PIN before DATE.
                let p: u32 = purpose.into();
                v.editor.pending_content_purpose = match p {
                    9..=12 => p + 1,
                    _ => p,
                };
            }
            Request::UpdateState { serial, reason } => {
                let reason: u32 = reason.into();
                let e = &mut v.editor;
                if serial != v.serial {
                    e.pending_surrounding = None;
                    return;
                }
                let reset = matches!(reason, 1..=3);
                if reset {
                    e.current_preedit = None;
                    e.surrounding = None;
                }
                let changed = e.pending_surrounding.is_some();
                if changed {
                    e.surrounding = e.pending_surrounding.take();
                }
                if let Some(id) = &host {
                    let (kind, flags) = wayland_content_to_android_input_type(
                        e.pending_content_hint,
                        e.pending_content_purpose,
                    );
                    let next = (id.clone(), kind, flags);
                    if t.last_pushed_input_type.as_ref() != Some(&next) {
                        push_input_type_to_android(id, kind, flags);
                        t.last_pushed_input_type = Some(next);
                    }
                    if changed || reset {
                        if let Some(s) = &e.surrounding {
                            update_editable_text(
                                id,
                                &s.text,
                                byte_offset_to_utf16_count(&s.text, s.cursor) as i32,
                                byte_offset_to_utf16_count(&s.text, s.anchor) as i32,
                                reset,
                            );
                        } else {
                            update_editable_text(id, "", 0, 0, true);
                        }
                    }
                }
            }
            _ => return,
        }
        t.sync_keyboard_target(host.as_ref());
    }
}
