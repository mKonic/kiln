//! The states of what scrolls, pagers, and what a pointer does to an element.
use crate::elements::*;
use crate::{here, none, sys, Handle, IntoCallback, ScrollState, ToKey};

/// What a scrollbar draws of something that scrolls: px along it, `i32::MAX` while unknown.
#[derive(Clone, Copy)]
pub struct ScrollIndicator(*const sys::kiln_scroll_indicator_state);
impl ScrollIndicator {
    pub fn raw(&self) -> *const sys::kiln_scroll_indicator_state { self.0 }
    pub fn scroll_offset(&self) -> i32 { unsafe { sys::kiln_scroll_indicator_state_scroll_offset(self.0) } }
    pub fn content_size(&self) -> i32 { unsafe { sys::kiln_scroll_indicator_state_content_size(self.0) } }
    pub fn viewport_size(&self) -> i32 { unsafe { sys::kiln_scroll_indicator_state_viewport_size(self.0) } }
}
impl Handle<sys::kiln_scroll_indicator_state> for ScrollIndicator {
    fn hold(self, _: &mut Keep) -> *mut sys::kiln_scroll_indicator_state { self.0.cast_mut() }
}
/// Any scrolling state, for what follows one, as a top bar does.
#[derive(Clone, Copy)]
pub struct Scrollable(*mut sys::kiln_scrollable_state);
impl Scrollable {
    pub fn raw(&self) -> *mut sys::kiln_scrollable_state { self.0 }
    pub fn indicator(&self) -> Option<ScrollIndicator> {
        let p = unsafe { sys::kiln_scrollable_state_scroll_indicator(self.0) };
        (!p.is_null()).then_some(ScrollIndicator(p))
    }
}
impl Handle<sys::kiln_scrollable_state> for Scrollable { fn hold(self, _: &mut Keep) -> *mut sys::kiln_scrollable_state { self.0 } }

impl ScrollState {
    /// px, at once.
    pub fn scroll_to(&self, v: i32) { unsafe { sys::kiln_scroll_state_scroll_to(self.0, v, none()) } }
    /// `done` runs when it arrives or is stopped.
    pub fn animate_to_then(&self, v: i32, done: impl FnMut() + 'static) { unsafe { sys::kiln_scroll_state_animate_to(self.0, v, done.into_callback()) } }
    pub fn scrollable(&self) -> Scrollable { Scrollable(unsafe { sys::kiln_scroll_state_scrollable(self.0) }) }
}

macro_rules! lazy_state { ($($(#[$doc:meta])* $name:ident $c:ident $remember:ident $remember_at:ident $c_remember:ident $index:ident $offset:ident
                           $forward:ident $backward:ident $scrollable:ident $to:ident $animate:ident;)*) => { $(
    $(#[$doc])*
    #[derive(Clone, Copy)]
    pub struct $name(pub(crate) *mut sys::$c);
    impl $name {
        pub fn raw(&self) -> *mut sys::$c { self.0 }
        pub fn first_visible_item_index(&self) -> i32 { unsafe { sys::$index(self.0) } }
        /// How far that item is scrolled out, px.
        pub fn first_visible_item_scroll_offset(&self) -> i32 { unsafe { sys::$offset(self.0) } }
        pub fn can_scroll_forward(&self) -> bool { unsafe { sys::$forward(self.0) } }
        pub fn can_scroll_backward(&self) -> bool { unsafe { sys::$backward(self.0) } }
        pub fn scrollable(&self) -> Scrollable { Scrollable(unsafe { sys::$scrollable(self.0) }) }
        /// At once; `offset` px further than the item's start.
        pub fn scroll_to_item(&self, index: i32, offset: i32) { unsafe { sys::$to(self.0, index, offset, none()) } }
        pub fn animate_scroll_to_item(&self, index: i32, offset: i32) { unsafe { sys::$animate(self.0, index, offset, none()) } }
        /// `done` runs when it arrives or is stopped.
        pub fn animate_scroll_to_item_then(&self, index: i32, offset: i32, done: impl FnMut() + 'static) {
            unsafe { sys::$animate(self.0, index, offset, done.into_callback()) }
        }
    }
    impl Handle<sys::$c> for $name { fn hold(self, _: &mut Keep) -> *mut sys::$c { self.0 } }
    #[track_caller]
    pub fn $remember() -> $name { $remember_at(0, 0) }
    /// Starting at an item, `offset` px further than its start.
    #[track_caller]
    pub fn $remember_at(index: i32, offset: i32) -> $name { $name(unsafe { sys::$c_remember(here(), index, offset) }) }
)* } }
lazy_state! {
    /// Where a lazy column or row is.
    LazyListState kiln_lazy_list_state remember_lazy_list_state remember_lazy_list_state_at kiln_remember_lazy_list_state
        kiln_lazy_list_state_first_visible_item_index kiln_lazy_list_state_first_visible_item_scroll_offset
        kiln_lazy_list_state_can_scroll_forward kiln_lazy_list_state_can_scroll_backward kiln_lazy_list_state_scrollable
        kiln_lazy_list_state_scroll_to_item kiln_lazy_list_state_animate_scroll_to_item;
    /// Where a lazy grid is.
    LazyGridState kiln_lazy_grid_state remember_lazy_grid_state remember_lazy_grid_state_at kiln_remember_lazy_grid_state
        kiln_lazy_grid_state_first_visible_item_index kiln_lazy_grid_state_first_visible_item_scroll_offset
        kiln_lazy_grid_state_can_scroll_forward kiln_lazy_grid_state_can_scroll_backward kiln_lazy_grid_state_scrollable
        kiln_lazy_grid_state_scroll_to_item kiln_lazy_grid_state_animate_scroll_to_item;
    /// Where a staggered grid is.
    LazyStaggeredGridState kiln_lazy_staggered_grid_state remember_lazy_staggered_grid_state remember_lazy_staggered_grid_state_at
        kiln_remember_lazy_staggered_grid_state
        kiln_lazy_staggered_grid_state_first_visible_item_index kiln_lazy_staggered_grid_state_first_visible_item_scroll_offset
        kiln_lazy_staggered_grid_state_can_scroll_forward kiln_lazy_staggered_grid_state_can_scroll_backward kiln_lazy_staggered_grid_state_scrollable
        kiln_lazy_staggered_grid_state_scroll_to_item kiln_lazy_staggered_grid_state_animate_scroll_to_item;
}

/// Which page a pager is at.
#[derive(Clone, Copy)]
pub struct PagerState(pub(crate) *mut sys::kiln_pager_state);
impl PagerState {
    pub fn raw(&self) -> *mut sys::kiln_pager_state { self.0 }
    /// The page closest to its place.
    pub fn current_page(&self) -> i32 { unsafe { sys::kiln_pager_state_current_page(self.0) } }
    /// The page it last came to rest at.
    pub fn settled_page(&self) -> i32 { unsafe { sys::kiln_pager_state_settled_page(self.0) } }
    /// How far the current page is from its place, -0.5 to 0.5 pages.
    pub fn current_page_offset_fraction(&self) -> f32 { unsafe { sys::kiln_pager_state_current_page_offset_fraction(self.0) } }
    pub fn scroll_to_page(&self, page: i32) { unsafe { sys::kiln_pager_state_scroll_to_page(self.0, page, none()) } }
    pub fn animate_scroll_to_page(&self, page: i32) { unsafe { sys::kiln_pager_state_animate_scroll_to_page(self.0, page, none()) } }
    /// `done` runs when it arrives or is stopped.
    pub fn animate_scroll_to_page_then(&self, page: i32, done: impl FnMut() + 'static) {
        unsafe { sys::kiln_pager_state_animate_scroll_to_page(self.0, page, done.into_callback()) }
    }
}
impl Handle<sys::kiln_pager_state> for PagerState { fn hold(self, _: &mut Keep) -> *mut sys::kiln_pager_state { self.0 } }
/// `page_count` is asked again when a state it reads changes.
#[track_caller]
pub fn remember_pager_state(initial_page: i32, page_count: impl FnMut() -> i32 + 'static) -> PagerState {
    PagerState(unsafe { sys::kiln_remember_pager_state(here(), initial_page, page_count.into_callback()) })
}
/// The same, starting so much of a page further: -0.5 to 0.5.
#[track_caller]
pub fn remember_pager_state_at(initial_page: i32, offset_fraction: impl Num, page_count: impl FnMut() -> i32 + 'static) -> PagerState {
    PagerState(unsafe { sys::kiln_remember_pager_state_at(here(), initial_page, offset_fraction.num(), page_count.into_callback()) })
}

macro_rules! pager { ($($(#[$doc:meta])* $name:ident $func:ident $c:ident;)*) => { $(
    element! {
        $(#[$doc])*
        $name $func(state: PagerState, page: impl IntoCallback<sys::kiln_fn_int>) |keep| {
            state: PagerState = state, page: sys::kiln_fn_int = page.into_callback(), options: sys::kiln_pager_options = init(sys::kiln_pager_options_init) }
        |s| sys::$c(s.key, s.modifier.0, s.state.0, &s.options, s.page)
    }
    impl $name {
        pub fn content_padding(self, all: impl Num) -> Self { let p = all.num(); self.content_padding_of(sys::kiln_padding { start: p, top: p, end: p, bottom: p }) }
        pub fn content_padding_of(mut self, p: sys::kiln_padding) -> Self { self.options.content_padding = p; self }
        /// Space between the pages, dp.
        pub fn gap(mut self, dp: impl Num) -> Self { self.options.page_spacing = dp.num(); self }
        /// Pages made ahead, on each side of the ones in view.
        pub fn keep_ready(mut self, pages: i32) -> Self { self.options.beyond_viewport_page_count = pages; self }
        pub fn scrollable(mut self, by_touch: bool) -> Self { self.options.user_scroll_enabled = by_touch; self }
        pub fn reversed(mut self) -> Self { self.options.reverse_layout = true; self }
        /// Pages so long, dp, instead of as long as the pager.
        pub fn page_size(mut self, dp: impl Num) -> Self { self.options.page_size = dp.num(); self }
        /// Pages as long as `size(available, spacing)` says, px.
        pub fn page_size_by(mut self, size: impl FnMut(i32, i32) -> i32 + 'static) -> Self { put(&mut self.options.page_size_by, size.into_callback()); self }
        /// Where the current page rests: 0 the start, 1 the centre, 2 the end.
        pub fn snap_position(mut self, position: i32) -> Self { self.options.snap_position = position; self }
        /// How many pages one fling may go (0: any number), and the part of a page a slow drag must pass to go on.
        pub fn snap(mut self, pages: i32, threshold: impl Num) -> Self { self.options.snap_pages = pages; self.options.snap_threshold = threshold.num(); self }
        /// Pages smaller than the pager across: -1 at the top or start, 0 in the middle, 1.
        pub fn align_pages(mut self, bias: impl Num) -> Self { self.options.cross_alignment = bias.num(); self }
        /// What keeps a page's state when it moves.
        pub fn page_key<K: ToKey>(mut self, mut key: impl FnMut(i32) -> K + 'static) -> Self {
            put(&mut self.options.page_key, (move |i: i32| key(i).to_key()).into_callback());
            self
        }
        /// How a fling goes on, instead of onto a page.
        pub fn fling(mut self, fling: impl Handle<sys::kiln_fling_behavior>) -> Self { self.options.fling = fling.hold(&mut self.keep); self }
        /// What happens at the ends, instead of the platform's stretch.
        pub fn overscroll(mut self, effect: impl Handle<sys::kiln_overscroll_effect>) -> Self { self.options.overscroll = effect.hold(&mut self.keep); self }
        /// Nothing happens at the ends.
        pub fn no_overscroll(mut self) -> Self { self.options.no_overscroll = true; self }
        /// What scrolls inside a page tells this, instead of what settles the pager first.
        pub fn page_nested_scroll(mut self, connection: impl Handle<sys::kiln_nested_scroll_connection>) -> Self { self.options.nested_scroll = connection.hold(&mut self.keep); self }
    }
)* } }
pager! {
    /// Pages to swipe through sideways; `page(index)` shows one.
    HorizontalPager horizontal_pager kiln_horizontal_pager;
    /// Pages to swipe through up and down.
    VerticalPager vertical_pager kiln_vertical_pager;
}

/// What a pointer or the focus does to the elements given it.
#[derive(Clone, Copy)]
pub struct InteractionSource(*mut sys::kiln_interaction_source);
impl InteractionSource {
    pub fn raw(&self) -> *mut sys::kiln_interaction_source { self.0 }
    pub fn is_pressed(&self) -> bool { unsafe { sys::kiln_interaction_source_is_pressed(self.0) } }
    pub fn is_hovered(&self) -> bool { unsafe { sys::kiln_interaction_source_is_hovered(self.0) } }
    pub fn is_focused(&self) -> bool { unsafe { sys::kiln_interaction_source_is_focused(self.0) } }
    pub fn is_dragged(&self) -> bool { unsafe { sys::kiln_interaction_source_is_dragged(self.0) } }
}
impl Handle<sys::kiln_interaction_source> for InteractionSource { fn hold(self, _: &mut Keep) -> *mut sys::kiln_interaction_source { self.0 } }
#[track_caller]
pub fn remember_interaction_source() -> InteractionSource { InteractionSource(unsafe { sys::kiln_remember_interaction_source(here()) }) }

/// Lets a scroll in kiln move the Android parent around it, as an app bar in a CoordinatorLayout;
/// for `nested_scroll`.
#[derive(Clone, Copy)]
pub struct NestedScrollConnection(pub(crate) *const sys::kiln_nested_scroll_connection);
#[track_caller]
pub fn remember_nested_scroll_interop_connection() -> NestedScrollConnection {
    NestedScrollConnection(unsafe { sys::kiln_remember_nested_scroll_interop_connection(here()) })
}
impl Handle<sys::kiln_nested_scroll_connection> for NestedScrollConnection {
    fn hold(self, _: &mut Keep) -> *mut sys::kiln_nested_scroll_connection { self.0.cast_mut() }
}
