//! Text with styled parts, links and elements in it, and how a text was laid out.
use crate::elements::*;
use crate::{from_c, sys, AnnotatedString, CStrBuf, IntoCallback, RawTextStyle, Styled, TextStyle};

/// Makes an [`AnnotatedString`]:
///
/// ```ignore
/// let t = TextBuilder::new().text("Read the ").link("https://example.com", "guide").text(", ")
///     .styled(TextStyle::new().bold(), |b| b.text("then start")).build();
/// ```
pub struct TextBuilder(*mut sys::kiln_text_builder);
impl Default for TextBuilder { fn default() -> Self { TextBuilder::new() } }
impl Drop for TextBuilder { fn drop(&mut self) { unsafe { sys::kiln_text_builder_free(self.0) } } }
impl TextBuilder {
    pub fn new() -> Self { TextBuilder(unsafe { sys::kiln_text_builder_new() }) }
    pub fn text(self, t: impl std::fmt::Display) -> Self {
        let t = CStrBuf::new(&t.to_string());
        unsafe { sys::kiln_text_builder_append(self.0, t.ptr()) };
        self
    }
    /// What `part` adds has this style.
    pub fn styled(self, style: impl Into<TextStyle>, part: impl FnOnce(TextBuilder) -> TextBuilder) -> Self {
        let s = RawTextStyle::new(&style.into());
        unsafe { sys::kiln_text_builder_push_style(self.0, s.raw()) };
        self.pop_after(part)
    }
    /// Opens `url` when pressed.
    pub fn link(self, url: &str, shown: impl std::fmt::Display) -> Self {
        let u = CStrBuf::new(url);
        unsafe { sys::kiln_text_builder_push_link_url(self.0, u.ptr(), Default::default()) };
        self.pop_after(|b| b.text(shown))
    }
    /// The same, with `on_click(url)` in place of opening it.
    pub fn link_with<R: Shown>(self, url: &str, on_click: impl FnMut(&str) -> R + 'static, part: impl FnOnce(TextBuilder) -> TextBuilder) -> Self {
        let u = CStrBuf::new(url);
        unsafe { sys::kiln_text_builder_push_link_url(self.0, u.ptr(), on_click.into_callback()) };
        self.pop_after(part)
    }
    /// A part that can be pressed: `on_click(tag)`.
    pub fn clickable<R: Shown>(self, tag: &str, on_click: impl FnMut(&str) -> R + 'static, part: impl FnOnce(TextBuilder) -> TextBuilder) -> Self {
        let t = CStrBuf::new(tag);
        unsafe { sys::kiln_text_builder_push_link_clickable(self.0, t.ptr(), on_click.into_callback()) };
        self.pop_after(part)
    }
    /// Room for the element that the text's `inline_content(id, ..)` shows; `instead` is what is
    /// copied and read aloud.
    pub fn inline_content(self, id: &str, instead: Option<&str>) -> Self {
        let (i, a) = (CStrBuf::new(id), instead.map(CStrBuf::new));
        unsafe { sys::kiln_text_builder_append_inline_content(self.0, i.ptr(), a.as_ref().map_or(std::ptr::null(), |a| a.ptr())) };
        self
    }
    /// A paragraph of its own: the style's alignment, line height, indent ...
    pub fn paragraph(self, style: impl Into<TextStyle>, part: impl FnOnce(TextBuilder) -> TextBuilder) -> Self {
        let s = RawTextStyle::new(&style.into());
        unsafe { sys::kiln_text_builder_push_paragraph(self.0, s.raw()) };
        self.pop_after(part)
    }
    /// An item of a list, behind a dot; one within another is further in.
    pub fn bullet(self, part: impl FnOnce(TextBuilder) -> TextBuilder) -> Self {
        unsafe { sys::kiln_text_builder_push_bullet(self.0) };
        self.pop_after(part)
    }
    /// A note to find again with [`AnnotatedString::annotation`].
    pub fn annotated(self, tag: &str, value: &str, part: impl FnOnce(TextBuilder) -> TextBuilder) -> Self {
        let (t, v) = (CStrBuf::new(tag), CStrBuf::new(value));
        unsafe { sys::kiln_text_builder_push_annotation(self.0, t.ptr(), v.ptr()) };
        self.pop_after(part)
    }
    pub fn append(self, t: &AnnotatedString) -> Self {
        unsafe { sys::kiln_text_builder_append_annotated(self.0, t.0) };
        self
    }
    pub fn build(self) -> AnnotatedString { AnnotatedString(crate::lent!(kiln_annotated_string_keep, sys::kiln_text_builder_build(self.0))) }
    fn pop_after(self, part: impl FnOnce(TextBuilder) -> TextBuilder) -> Self {
        let b = part(self);
        unsafe { sys::kiln_text_builder_pop(b.0) };
        b
    }
}

element! {
    /// Text with styled parts and links.
    AnnotatedText annotated_text(text: impl crate::Handle<sys::kiln_annotated_string>) |keep| {
        text: *mut sys::kiln_annotated_string = text.hold(&mut keep), style: TextStyle = TextStyle::new(),
        options: sys::kiln_basic_text_options = init(sys::kiln_basic_text_options_init), inline: Vec<sys::kiln_inline_content> = Vec::new() }
    |s| {
        let style = s.keep.style(s.style.clone());
        s.options.inline_content = s.inline.as_ptr();
        s.options.inline_content_count = s.inline.len();
        sys::kiln_basic_annotated_text(s.key, s.text, s.modifier.0, style, &s.options)
    }
}
impl Styled for AnnotatedText { fn __style(&mut self) -> &mut TextStyle { &mut self.style } }
impl AnnotatedText {
    /// The element at the place `TextBuilder::inline_content(id, ..)` made, `width` x `height` sp.
    /// `content` is given the text that stands for it.
    pub fn inline_content<R: Shown>(mut self, id: &str, width: impl Num, height: impl Num, align: impl Into<sys::kiln_placeholder_vertical_align>,
                                    content: impl FnMut(&str) -> R + 'static) -> Self {
        let sp = |value| sys::kiln_text_unit { value, type_: sys::kiln_text_unit_type::KILN_TEXT_UNIT_SP };
        let id = self.keep.str(id);
        self.inline.push(sys::kiln_inline_content { id, width: sp(width.num()), height: sp(height.num()), vertical_align: align.into(), content: content.into_callback() });
        self
    }
}

macro_rules! text_settings { ($($t:ident)*) => { $(impl $t {
    /// At most `n` lines, the last ending in … when there is more.
    pub fn max_lines(mut self, n: i32) -> Self {
        self.options.max_lines = n;
        self.options.overflow = sys::kiln_text_overflow::KILN_TEXT_OVERFLOW_ELLIPSIS;
        self
    }
    /// One line, ending in … when there is more.
    pub fn single_line(self) -> Self { self.max_lines(1) }
    pub fn min_lines(mut self, n: i32) -> Self { self.options.min_lines = n; self }
    pub fn no_wrap(mut self) -> Self { self.options.soft_wrap = false; self }
    /// What happens to text there is no room for.
    pub fn overflow(mut self, o: impl Into<sys::kiln_text_overflow>) -> Self { self.options.overflow = o.into(); self }
    /// After each layout.
    pub fn on_text_layout<R: Shown>(mut self, mut f: impl FnMut(&TextLayout) -> R + 'static) -> Self {
        let c = move |l: *const sys::kiln_text_layout_result| f(&TextLayout::of(l));
        put(&mut self.options.on_text_layout, c.into_callback());
        self
    }
})* } }
text_settings!(Text AnnotatedText);

/// How a text was laid out. Offsets count UTF-16 units, as Compose's do; positions are px in the
/// text's space. It can be kept.
pub struct TextLayout(*mut sys::kiln_text_layout_result);
impl Clone for TextLayout { fn clone(&self) -> Self { TextLayout::of(self.0) } }
impl Drop for TextLayout { fn drop(&mut self) { unsafe { sys::kiln_text_layout_result_free(self.0) } } }
impl TextLayout {
    /// From a raw one, valid now.
    pub fn of(raw: *const sys::kiln_text_layout_result) -> Self { TextLayout(unsafe { sys::kiln_text_layout_result_keep(raw) }) }
    pub fn raw(&self) -> *const sys::kiln_text_layout_result { self.0 }
    pub fn size(&self) -> sys::kiln_int_size { unsafe { sys::kiln_text_layout_result_size(self.0) } }
    pub fn first_baseline(&self) -> f32 { unsafe { sys::kiln_text_layout_result_first_baseline(self.0) } }
    pub fn last_baseline(&self) -> f32 { unsafe { sys::kiln_text_layout_result_last_baseline(self.0) } }
    pub fn did_overflow_width(&self) -> bool { unsafe { sys::kiln_text_layout_result_did_overflow_width(self.0) } }
    pub fn did_overflow_height(&self) -> bool { unsafe { sys::kiln_text_layout_result_did_overflow_height(self.0) } }
    /// Some of the text is not shown.
    pub fn has_visual_overflow(&self) -> bool { unsafe { sys::kiln_text_layout_result_has_visual_overflow(self.0) } }
    pub fn line_count(&self) -> i32 { unsafe { sys::kiln_text_layout_result_line_count(self.0) } }
    pub fn line_start(&self, line: i32) -> i32 { unsafe { sys::kiln_text_layout_result_line_start(self.0, line) } }
    /// `visible`: without the spaces and the line break at its end.
    pub fn line_end(&self, line: i32, visible: bool) -> i32 { unsafe { sys::kiln_text_layout_result_line_end(self.0, line, visible) } }
    pub fn is_line_ellipsized(&self, line: i32) -> bool { unsafe { sys::kiln_text_layout_result_is_line_ellipsized(self.0, line) } }
    pub fn line_top(&self, line: i32) -> f32 { unsafe { sys::kiln_text_layout_result_line_top(self.0, line) } }
    pub fn line_bottom(&self, line: i32) -> f32 { unsafe { sys::kiln_text_layout_result_line_bottom(self.0, line) } }
    pub fn line_baseline(&self, line: i32) -> f32 { unsafe { sys::kiln_text_layout_result_line_baseline(self.0, line) } }
    pub fn line_left(&self, line: i32) -> f32 { unsafe { sys::kiln_text_layout_result_line_left(self.0, line) } }
    pub fn line_right(&self, line: i32) -> f32 { unsafe { sys::kiln_text_layout_result_line_right(self.0, line) } }
    pub fn line_for_offset(&self, offset: i32) -> i32 { unsafe { sys::kiln_text_layout_result_line_for_offset(self.0, offset) } }
    pub fn line_for_y(&self, y: f32) -> i32 { unsafe { sys::kiln_text_layout_result_line_for_y(self.0, y) } }
    /// Where `offset` is along its line; `primary`: in the direction the paragraph is read.
    pub fn horizontal_position(&self, offset: i32, primary: bool) -> f32 { unsafe { sys::kiln_text_layout_result_horizontal_position(self.0, offset, primary) } }
    pub fn offset_for_position(&self, x: f32, y: f32) -> i32 { unsafe { sys::kiln_text_layout_result_offset_for_position(self.0, sys::kiln_offset { x, y }) } }
    pub fn bounding_box(&self, offset: i32) -> sys::kiln_rect { unsafe { sys::kiln_text_layout_result_bounding_box(self.0, offset) } }
    pub fn cursor_rect(&self, offset: i32) -> sys::kiln_rect { unsafe { sys::kiln_text_layout_result_cursor_rect(self.0, offset) } }
}

impl AnnotatedString {
    /// HTML as Android reads it: b, i, u, headings, lists, links ... `link_style`: how links look.
    pub fn from_html(html: &str, link_style: impl Into<TextStyle>) -> Self {
        let (h, s) = (CStrBuf::new(html), RawTextStyle::new(&link_style.into()));
        AnnotatedString(crate::lent!(kiln_annotated_string_keep, sys::kiln_annotated_string_from_html(h.ptr(), s.raw(), Default::default())))
    }
    /// The same, with `on_link(address)` in place of opening it.
    pub fn from_html_with<R: Shown>(html: &str, link_style: impl Into<TextStyle>, on_link: impl FnMut(&str) -> R + 'static) -> Self {
        let (h, s) = (CStrBuf::new(html), RawTextStyle::new(&link_style.into()));
        AnnotatedString(crate::lent!(kiln_annotated_string_keep, sys::kiln_annotated_string_from_html(h.ptr(), s.raw(), on_link.into_callback())))
    }
    /// In other letters (`KILN_CASE_UPPER` ...); its styles go with them. `language`: the user's when empty.
    pub fn change_case(&self, change: sys::kiln_case_change, language: &str) -> Self {
        let l = CStrBuf::new(language);
        AnnotatedString(crate::lent!(kiln_annotated_string_keep, sys::kiln_annotated_string_change_case(self.0, change, l.ptr())))
    }
    pub fn text(&self) -> String { from_c(unsafe { sys::kiln_annotated_string_text(self.0) }) }
    /// In UTF-16 units.
    pub fn length(&self) -> i32 { unsafe { sys::kiln_annotated_string_length(self.0) } }
    pub fn annotation(&self, tag: &str, offset: i32) -> Option<String> {
        let t = CStrBuf::new(tag);
        let v = unsafe { sys::kiln_annotated_string_annotation(self.0, t.ptr(), offset) };
        if v.is_null() { None } else { Some(from_c(v)) }
    }
}

impl RawTextStyle {
    /// This, with what `other` sets in place of its own.
    pub fn merge(&self, other: &RawTextStyle) -> RawTextStyle { RawTextStyle(crate::lent!(kiln_text_style_keep, sys::kiln_text_style_merge(self.0, other.0))) }
}
impl Clone for RawTextStyle { fn clone(&self) -> Self { RawTextStyle(unsafe { sys::kiln_text_style_keep(self.0) }) } }

/// The texts of a string array resource; none when there is no such array.
pub fn string_array_resource(name: &str) -> Vec<String> {
    let n = CStrBuf::new(name);
    (0..unsafe { sys::kiln_string_array_resource_count(n.ptr()) }).map(|i| from_c(unsafe { sys::kiln_string_array_resource_at(n.ptr(), i) })).collect()
}
/// The numbers of an integer array resource; none when there is no such array.
pub fn int_array_resource(name: &str) -> Vec<i32> {
    let n = CStrBuf::new(name);
    (0..unsafe { sys::kiln_int_array_resource_count(n.ptr()) }).map(|i| unsafe { sys::kiln_int_array_resource_at(n.ptr(), i) }).collect()
}
pub fn int_resource(name: &str) -> Option<i32> {
    let (n, mut v) = (CStrBuf::new(name), 0);
    unsafe { sys::kiln_int_resource(n.ptr(), &mut v) }.then_some(v)
}
pub fn bool_resource(name: &str) -> Option<bool> {
    let (n, mut v) = (CStrBuf::new(name), false);
    unsafe { sys::kiln_bool_resource(n.ptr(), &mut v) }.then_some(v)
}
