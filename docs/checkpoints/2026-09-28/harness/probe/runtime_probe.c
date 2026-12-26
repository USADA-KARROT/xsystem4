#include <assert.h>
#include <stdint.h>
static void probe_entry(int fno);
static void probe_return(int fno, int page);
static void probe_step(unsigned op);
static void observer_probe_step(void);
static void delegate_reentrancy_probe_step(void);
static int probe_key_is_down(int key);
static void personality_probe_step(void);
static void iface_arg_probe_step(void);
static void title_review_probe_step(void);
static void third_review_probe_step(void);
static void working_cards_probe_step(void);
static void option_array_probe_step(void);
static void array_literal_probe_step(void);
static void array_emptied_probe_step(void);
static void delegate_values_probe_step(void);
static void global_init_probe_step(void);
static void global_init_probe_return(int fno);
static void delegate_cursor_probe_step(void);
static void array_construct_probe_step(void);
static void key_consumer_probe_step(void);
static void resume_frames_probe_step(void);
static void resume_unreadable_probe_step(void);
#include "instrumented-vm.inc"
#include FFI_SOURCE

static unsigned long calls[40000], returns[40000], steps[40000], total_steps;
static unsigned long probe_step_budget=1000000; // a mode that runs the whole alloc function raises it
static int captured_slot=-1, observer_slot=-1;
static int clock_ms;
static int probe_clock(void) { return clock_ms; }
static void *probe_real_system_error; // the engine's own, for script-notice
static struct string *probe_system_error(struct string *message) {
    (void)message;
    fprintf(stderr,"PROBE unexpected system.Error in fno=%d\n",call_stack_ptr?call_stack[call_stack_ptr-1].fno:-1);
    exit(93);
}
static void probe_entry(int fno) { if(fno>=0 && fno<40000)calls[fno]++; }
static void probe_return(int fno, int page) {
    (void)page;
    if(fno>=0 && fno<40000)returns[fno]++;
    global_init_probe_return(fno);
}
static void probe_step(unsigned op) {
    (void)op;
    if(++total_steps > probe_step_budget) { fprintf(stderr,"PROBE instruction budget exceeded\n");exit(90); }
    if(call_stack_ptr>0)steps[call_stack[call_stack_ptr-1].fno]++;
    key_consumer_probe_step();
    observer_probe_step();
    delegate_reentrancy_probe_step();
    personality_probe_step();
    iface_arg_probe_step();
    title_review_probe_step();
    third_review_probe_step();
    working_cards_probe_step();
    option_array_probe_step();
    array_literal_probe_step();
    array_emptied_probe_step();
    delegate_values_probe_step();
    global_init_probe_step();
    delegate_cursor_probe_step();
    array_construct_probe_step();
    resume_frames_probe_step();
    resume_unreadable_probe_step();
}
static size_t live_slots(void) {
    size_t n=0;for(size_t i=2;i<heap_size;i++)if(HEAP_REF(i)>0)n++;return n;
}
// A new object's wrap<struct> members hold nothing until its constructor
// stores something there. For a case that uses an object it did not construct:
// gives each of them (and those of the objects made) an object of its own.
static void give_wrapped_objects(int slot,int depth) {
    if(depth>8||slot<=1||!heap_index_valid(slot)||!heap[slot].page||heap[slot].page->type!=STRUCT_PAGE)return;
    int no=heap[slot].page->index;
    if(no<0||no>=ain->nr_structures)return;
    for(int m=0;m<ain->structures[no].nr_members;m++) {
        const struct ain_type *t=&ain->structures[no].members[m].type;
        if(t->data!=AIN_WRAP||!t->array_type||t->array_type->data!=AIN_STRUCT||t->struc<0
           ||heap[slot].page->values[m].i!=-1)continue;
        int inner=alloc_struct(t->struc);
        heap[slot].page->values[m].i=inner;
        give_wrapped_objects(inner,depth+1);
    }
}
static void call_method0(int fno,int object) {
    int sp=stack_ptr,csp=call_stack_ptr;
    vm_call(fno,object);
    assert(call_stack_ptr==csp);
    assert(stack_ptr==sp+ain_return_slots_type(&ain->functions[fno].return_type));
}
static void init_probe(const char *path) {
    int error=0;ain=ain_open(path,&error);assert(ain && ain->version==14);
    initialize_instructions(ain->version);
    stack_size=INITIAL_STACK_SIZE;stack=xcalloc(stack_size,sizeof(*stack));
    for(int i=0;i<ain->nr_strings;i++)if(ain->strings[i])ain->strings[i]->ref++;
    for(int i=0;i<ain->nr_messages;i++)if(ain->messages[i])ain->messages[i]->ref++;
    heap_init();init_func_flags();
    // Experiment: exercise original timer scripts, not the legacy native timer
    // substitution. No bytecode/function bodies are replaced.
    for(int i=0;i<ain->nr_functions;i++)func_flags[i]&=~(FUNC_FLAG_CASTIMER_MGR|FUNC_FLAG_CASTIMER_INST);
    heap[0].ref=heap[global_page_slot].ref=1;
    heap[0].type=heap[global_page_slot].type=VM_PAGE;
    heap[0].seq=heap_next_seq++;heap[global_page_slot].seq=heap_next_seq++;
    heap[0].page=alloc_page(ARRAY_PAGE,AIN_VOID,64);
    heap[global_page_slot].page=alloc_page(GLOBAL_PAGE,0,ain->nr_globals);
    for(int i=0;i<ain->nr_globals;i++)heap[global_page_slot].page->values[i].i=-1;
    instr_ptr=VM_RETURN;
    extern struct static_library lib_system;
    static_library_replace(&lib_system,"GetTime",probe_clock);
    for(int i=0;!probe_real_system_error&&lib_system.functions[i].name;i++)
        if(!strcmp(lib_system.functions[i].name,"Error"))probe_real_system_error=lib_system.functions[i].fun;
    static_library_replace(&lib_system,"Error",probe_system_error);
    extern struct static_library lib_IbisInputEngine;
    static_library_replace(&lib_IbisInputEngine,"Key_IsDown",probe_key_is_down);
    // Link the production services without unrelated save/UI module startup.
    link_libraries();
}
#include "observer_fixture.inc"
#include "delegate_reentrancy_fixture.inc"
#include "click_fixture.inc"
#include "xassign_contract.inc"
#include "heap_reuse_fixture.inc"
#include "personality_fixture.inc"
#include "first_overload_fixture.inc"
#include "array_overload_fixture.inc"
#include "bound_overload_fixture.inc"
#include "findlast_fixture.inc"
#include "order_fixture.inc"
#include "unique_fixture.inc"
#include "fill_copy_fixture.inc"
#include "fill_copy_extra_fixture.inc"
#include "math_fixture.inc"
#include "sort_fixture.inc"
#include "string_fixture.inc"
#include "gbk_chars_fixture.inc"
#include "cif_fixture.inc"
#include "activity_text_fixture.inc"
#include "dialogue_model_fixture.inc"
#include "dialogue_copy_fixture.inc"
#include "save_persist_fixture.inc"
#include "save_fixes_fixture.inc"
#include "parts_reverse_fixture.inc"
#include "reverse_inherit_fixture.inc"
#include "iface_arg_fixture.inc"
#include "icast_fixture.inc"
#include "shuffle_fixture.inc"
#include "delegate_args_fixture.inc"
#include "text_metrics_fixture.inc"
#include "base_ui_fixture.inc"
#include "base_ui_review_fixture.inc"
#include "frame_pacing_fixture.inc"
#include "title_review_fixture.inc"
#include "third_review_fixture.inc"
#include "mojibake_fixture.inc"
#include "logo_gloss_fixture.inc"
#include "clip_area_fixture.inc"
#include "input_nesting_fixture.inc"
#include "gauge_fixture.inc"
#include "working_cards_fixture.inc"
#include "alpha_inherit_fixture.inc"
#include "text_default_fixture.inc"
#include "layout_box_fixture.inc"
#include "construction_fixture.inc"
#include "free_box_fixture.inc"
#include "text_size_fixture.inc"
#include "click_permission_fixture.inc"
#include "panel_fixture.inc"
#include "option_array_fixture.inc"
#include "ex_name_list_fixture.inc"
#include "option_return_fixture.inc"
#include "array_literal_fixture.inc"
#include "arg_ownership_fixture.inc"
#include "global_init_fixture.inc"
#include "controller_id_fixture.inc"
#include "layer_root_fixture.inc"
#include "delegate_cursor_fixture.inc"
#include "aref_value_fixture.inc"
#include "parts_transform_fixture.inc"
#include "construction_cmds_fixture.inc"
#include "numeral_fixture.inc"
#include "option_member_fixture.inc"
#include "backlog_text_fixture.inc"
#include "key_wait_fixture.inc"
#include "dialogue_fade_fixture.inc"
#include "array_construct_fixture.inc"
#include "construction_cg_fixture.inc"
#include "audio_init_fixture.inc"
#include "movie_audio_only_fixture.inc"
#include "apeg_video_fixture.inc"
#include "parts_upper_left_fixture.inc"
#include "array_primitive_fixture.inc"
#include "msgskip_msk_fixture.inc"
#include "config_widgets_fixture.inc"
#include "scrollbar_knob_fixture.inc"
#include "read_color_fixture.inc"
#include "input_model_fixture.inc"
#include "system_reset_fixture.inc"
#include "confirm_exit_fixture.inc"
#include "save_thumbnail_fixture.inc"
#include "v13_heap_fixture.inc"
#include "heap_version_boundary_fixture.inc"
#include "activity_release_fixture.inc"
#include "parts_rotate_xy_fixture.inc"
#include "button_text_fixture.inc"
#include "gradation_text_fixture.inc"
#include "cg_scale_copy_fixture.inc"
#include "construction_shapes_fixture.inc"
#include "cg_deform_fixture.inc"
#include "auto_input_fixture.inc"
#include "live_input_fixture.inc"
#include "hover_events_fixture.inc"
#include "end_keys_fixture.inc"
#include "wheel_events_fixture.inc"
#include "sound_groups_fixture.inc"
#include "sound_gain_fixture.inc"
#include "sound_fade_interrupt_fixture.inc"
#include "construction_preview_fixture.inc"
#include "sound_rewind_fixture.inc"
#include "layer_input_fixture.inc"
#include "parts_sound_name_fixture.inc"
#include "sound_se_fixture.inc"
#include "activity_capacity_fixture.inc"
#include "key_events_fixture.inc"
#include "key_scrollbar_fixture.inc"
#include "key_consumer_fixture.inc"
#include "forked_cases.inc"
#include "save_text_lines_fixture.inc"
#include "text_reuse_fixture.inc"
#include "movie_audio_length_fixture.inc"
#include "parts_leaks_fixture.inc"
#include "math_inverse_fixture.inc"
#include "msgwin_config_fixture.inc"
#include "cursor_config_fixture.inc"
#include "msgwin_showlink_fixture.inc"
#include "hll_param_handover_fixture.inc"
#include "construction_in_rect_fixture.inc"
#include "encoding_fixture.inc"
#include "drag_flag_fixture.inc"
#include "array_struct_copy_fixture.inc"
#include "array_enum_member_fixture.inc"
#include "wrap_local_init_fixture.inc"
#include "resume_image_fixture.inc"
#include "resume_v13_guard_fixture.inc"
#include "parts_image_fixture.inc"
#include "parts_v13_wrap_ffi_fixture.inc"
#include "activity_image_fixture.inc"
#include "user_component_image_fixture.inc"
#include "parts_speedup_image_fixture.inc"
#include "resume_frames_fixture.inc"
#include "resume_comments_fixture.inc"
#include "resume_env_guard_fixture.inc"
#include "resume_delegate_mismatch_fixture.inc"
#include "resume_c_entry_fixture.inc"
#include "resume_marker_fixture.inc"
#include "resume_unreadable_fixture.inc"
#include "struct_assign_string_fixture.inc"
#include "struct_assign_share_fixture.inc"
#include "window_policy_fixture.inc"
#include "window_filter_oracle.inc"
#include "window_alpha_fixture.inc"
#include "window_present_fixture.inc"
#include "parts_load_failure_fixture.inc"
#include "resume_write_fallback_fixture.inc"
#include "backlog_save_fixture.inc"
#include "script_notice_fixture.inc"
#include "snapshot_thread_fixture.inc"
#include "button_setters_fixture.inc"
#include "afa_search_fixture.inc"
#include "array_string_lookup_fixture.inc"
#include "string_result_args_fixture.inc"
#include "array_string_store_fixture.inc"
#include "snapshot_pages_fixture.inc"
#include "array_emptied_fixture.inc"
#include "first_store_fixture.inc"
#include "delegate_values_fixture.inc"
#include "resume_prune_fixture.inc"
#include "parts_copy_fixture.inc"
#include "../deleted_event_fixture.inc"
int main(int argc,char **argv) {
    assert(argc==3);init_probe(argv[1]);
    gk_probe_enable_from_env();
    printf("PROBE initialized real VM/AIN, %d functions, live slots %zu\n",ain->nr_functions,live_slots());
    fflush(stdout);
    if(!strcmp(argv[2],"personality-literal")) {test_personality_literal();return 0;}
    if(!strcmp(argv[2],"personality-caller")) {test_personality_caller_owned();return 0;}
    if(!strcmp(argv[2],"personality")) {test_personality_literal();test_personality_caller_owned();return 0;}
    if(!strcmp(argv[2],"first-overload"))return test_first_overload();
    if(!strcmp(argv[2],"overload-shapes"))return test_overload_shapes();
    if(!strcmp(argv[2],"bound-overload"))return test_bound_overload();
    if(!strcmp(argv[2],"findlast"))return test_findlast();
    if(!strcmp(argv[2],"order"))return test_order();
    if(!strcmp(argv[2],"unique"))return test_unique();
    if(!strncmp(argv[2],"fc-",3))return test_fill_copy(argv[2]);
    if(!strcmp(argv[2],"fill-copy-extra"))return test_fill_copy_extra();
    if(!strcmp(argv[2],"math"))return test_math();
    if(!strcmp(argv[2],"sort"))return test_sort();
    if(!strcmp(argv[2],"string"))return test_string();
    if(!strcmp(argv[2],"gbk-string"))return test_gbk_string();
    if(!strcmp(argv[2],"gbk-vm"))return test_gbk_vm();
    if(!strcmp(argv[2],"gbk-detect"))return test_gbk_detect();
    if(!strcmp(argv[2],"sjis-chars"))return test_sjis_chars();
    if(!strcmp(argv[2],"cif"))return test_cif();
    if(!strcmp(argv[2],"activity-text"))return test_activity_text();
    if(!strcmp(argv[2],"dialogue-model"))return test_dialogue_model();
    if(!strcmp(argv[2],"dialogue-copy"))return test_dialogue_copy();
    if(!strcmp(argv[2],"save-list"))return test_save_list();
    if(!strcmp(argv[2],"save-roundtrip"))return test_save_roundtrip();
    if(!strcmp(argv[2],"save-comment"))return test_save_comment();
    if(!strcmp(argv[2],"save-fixes"))return test_save_fixes();
    if(!strcmp(argv[2],"parts-reverse"))return test_parts_reverse();
    if(!strcmp(argv[2],"reverse-inherit"))return test_reverse_inherit();
    if(!strcmp(argv[2],"iface-arg"))return test_iface_arg();
    if(!strcmp(argv[2],"icast"))return test_icast();
    if(!strcmp(argv[2],"shuffle"))return test_shuffle();
    if(!strcmp(argv[2],"delegate-args"))return test_delegate_args();
    if(!strcmp(argv[2],"text-metrics"))return test_text_metrics();
    if(!strcmp(argv[2],"base-ui"))return test_base_ui();
    if(!strcmp(argv[2],"base-ui-review"))return test_base_ui_review();
    if(!strcmp(argv[2],"frame-pacing"))return test_frame_pacing();
    if(!strcmp(argv[2],"title-review"))return test_title_review();
    if(!strcmp(argv[2],"third-review"))return test_third_review();
    if(!strcmp(argv[2],"mojibake"))return test_mojibake();
    if(!strcmp(argv[2],"logo-gloss"))return test_logo_gloss();
    if(!strcmp(argv[2],"clip-area"))return test_clip_area();
    if(!strcmp(argv[2],"input-nesting"))return test_input_nesting();
    if(!strcmp(argv[2],"gauge"))return test_gauge();
    if(!strcmp(argv[2],"working-cards"))return test_working_cards();
    if(!strcmp(argv[2],"alpha-inherit"))return test_alpha_inherit();
    if(!strcmp(argv[2],"text-default"))return test_text_default();
    if(!strcmp(argv[2],"layout-box"))return test_layout_box();
    if(!strcmp(argv[2],"construction"))return test_construction();
    if(!strcmp(argv[2],"free-box"))return test_free_box();
    if(!strcmp(argv[2],"text-size"))return test_text_size();
    if(!strcmp(argv[2],"click-permission"))return test_click_permission();
    if(!strcmp(argv[2],"panel"))return test_panel();
    if(!strcmp(argv[2],"option-array"))return test_option_array();
    if(!strcmp(argv[2],"ex-name-list"))return test_ex_name_list();
    if(!strcmp(argv[2],"option-return"))return test_option_return();
    if(!strcmp(argv[2],"array-literal"))return test_array_literal();
    if(!strcmp(argv[2],"arg-ownership"))return test_arg_ownership();
    if(!strcmp(argv[2],"global-init"))return test_global_init();
    if(!strcmp(argv[2],"controller-id"))return test_controller_id();
    if(!strcmp(argv[2],"layer-root"))return test_layer_root();
    if(!strcmp(argv[2],"delegate-cursor"))return test_delegate_cursor();
    if(!strcmp(argv[2],"aref-value"))return test_aref_value();
    if(!strcmp(argv[2],"parts-transform"))return test_parts_transform();
    if(!strcmp(argv[2],"construction-cmds"))return test_construction_cmds();
    if(!strcmp(argv[2],"numeral"))return test_numeral();
    if(!strcmp(argv[2],"option-member"))return test_option_member();
    if(!strcmp(argv[2],"backlog-text"))return test_backlog_text();
    if(!strcmp(argv[2],"key-wait"))return test_key_wait();
    if(!strcmp(argv[2],"dialogue-fade"))return test_dialogue_fade();
    if(!strcmp(argv[2],"array-construct"))return test_array_construct();
    if(!strcmp(argv[2],"construction-cg"))return test_construction_cg();
    if(!strcmp(argv[2],"audio-init"))return test_audio_init();
    if(!strcmp(argv[2],"movie-audio-only"))return test_movie_audio_only();
    if(!strcmp(argv[2],"apeg-video"))return test_apeg_video();
    if(!strcmp(argv[2],"parts-upper-left"))return test_parts_upper_left();
    if(!strcmp(argv[2],"array-primitive"))return test_array_primitive();
    if(!strcmp(argv[2],"msgskip-msk"))return test_msgskip_msk();
    if(!strcmp(argv[2],"msgskip-msk-file"))return test_msgskip_msk_file();
    if(!strcmp(argv[2],"config-widgets"))return test_config_widgets();
    if(!strcmp(argv[2],"scrollbar-knob"))return test_scrollbar_knob();
    if(!strcmp(argv[2],"read-color"))return test_read_color();
    if(!strcmp(argv[2],"input-model"))return test_input_model();
    if(!strcmp(argv[2],"system-reset"))return test_system_reset();
    if(!strcmp(argv[2],"confirm-exit"))return test_confirm_exit();
    if(!strcmp(argv[2],"save-thumbnail"))return test_save_thumbnail();
    if(!strcmp(argv[2],"v13-heap"))return test_v13_heap();
    if(!strcmp(argv[2],"heap-version-boundary"))return test_heap_version_boundary();
    if(!strcmp(argv[2],"activity-release"))return test_activity_release();
    if(!strcmp(argv[2],"activity-capacity"))return test_activity_capacity();
    if(!strcmp(argv[2],"parts-rotate-xy"))return test_parts_rotate_xy();
    if(!strcmp(argv[2],"button-text"))return test_button_text();
    if(!strcmp(argv[2],"gradation-text"))return test_gradation_text();
    if(!strcmp(argv[2],"cg-scale-copy"))return test_cg_scale_copy();
    if(!strcmp(argv[2],"construction-shapes"))return test_construction_shapes();
    if(!strcmp(argv[2],"cg-deform"))return test_cg_deform();
    if(!strcmp(argv[2],"auto-input"))return test_auto_input();
    if(!strcmp(argv[2],"live-input"))return test_live_input();
    if(!strcmp(argv[2],"hover-events"))return test_hover_events();
    if(!strcmp(argv[2],"end-keys"))return test_end_keys();
    if(!strcmp(argv[2],"wheel-events"))return test_wheel_events();
    if(!strcmp(argv[2],"sound-groups"))return test_sound_groups();
    if(!strcmp(argv[2],"sound-gain"))return test_sound_gain();
    if(!strcmp(argv[2],"sound-fade-interrupt"))return test_sound_fade_interrupt();
    if(!strcmp(argv[2],"construction-preview"))return test_construction_preview();
    if(!strcmp(argv[2],"sound-rewind"))return test_sound_rewind();
    if(!strcmp(argv[2],"layer-input"))return test_layer_input();
    if(!strcmp(argv[2],"parts-sound-name"))return test_parts_sound_name();
    if(!strcmp(argv[2],"sound-se"))return test_sound_se();
    if(!strcmp(argv[2],"key-events"))return test_key_events();
    if(!strcmp(argv[2],"key-scrollbar"))return test_key_scrollbar();
    if(!strcmp(argv[2],"key-consumer"))return test_key_consumer();
    if(!strcmp(argv[2],"save-text-lines"))return test_save_text_lines();
    if(!strcmp(argv[2],"text-reuse"))return test_text_reuse();
    if(!strcmp(argv[2],"movie-audio-length"))return test_movie_audio_length();
    if(!strcmp(argv[2],"parts-leaks"))return test_parts_leaks();
    if(!strcmp(argv[2],"math-inverse-trig"))return test_math_inverse_trig();
    if(!strcmp(argv[2],"msgwin-rates"))return test_msgwin_rates();
    if(!strcmp(argv[2],"msgwin-sample"))return test_msgwin_sample();
    if(!strcmp(argv[2],"font-cache"))return test_font_cache();
    if(!strcmp(argv[2],"mouse-cursor"))return test_mouse_cursor();
    if(!strcmp(argv[2],"screensaver"))return test_screensaver();
    if(!strcmp(argv[2],"msgwin-showlink"))return test_msgwin_showlink();
    if(!strcmp(argv[2],"hll-param-handover"))return test_hll_param_handover();
    if(!strcmp(argv[2],"construction-in-rect"))return test_construction_in_rect();
    if(!strcmp(argv[2],"encoding-select"))return test_encoding_select();
    if(!strcmp(argv[2],"mosaic-effect"))return test_mosaic_effect();
    if(!strcmp(argv[2],"mosaic-render"))return test_mosaic_render();
    if(!strcmp(argv[2],"window-policy"))return test_window_policy();
    if(!strcmp(argv[2],"window-present"))return test_window_present();
    if(!strcmp(argv[2],"window-present-helper"))return wp_present_helper();
    if(!strcmp(argv[2],"window-host-helper"))return wp_host_helper();
    if(!strcmp(argv[2],"drag-flag"))return test_drag_flag();
    if(!strcmp(argv[2],"array-struct-copy"))return test_array_struct_copy();
    if(!strcmp(argv[2],"array-enum-member"))return test_array_enum_member();
    if(!strcmp(argv[2],"wrap-local-init"))return test_wrap_local_init();
    if(!strcmp(argv[2],"resume-image"))return test_resume_image();
    if(!strcmp(argv[2],"resume-v13-guard"))return test_resume_v13_guard();
    if(!strcmp(argv[2],"parts-image"))return test_parts_image();
    if(!strcmp(argv[2],"parts-v13-wrap-ffi"))return test_parts_v13_wrap_ffi();
    if(!strcmp(argv[2],"activity-image"))return test_activity_image();
    if(!strcmp(argv[2],"user-component-image"))return test_user_component_image();
    if(!strcmp(argv[2],"parts-speedup-image"))return test_parts_speedup_image();
    if(!strcmp(argv[2],"resume-frames"))return test_resume_frames();
    if(!strcmp(argv[2],"resume-comments"))return test_resume_comments();
    if(!strcmp(argv[2],"resume-env-guard"))return test_resume_env_guard();
    if(!strcmp(argv[2],"resume-delegate-mismatch"))return test_resume_delegate_mismatch();
    if(!strcmp(argv[2],"resume-c-entry"))return test_resume_c_entry();
    if(!strcmp(argv[2],"resume-marker"))return test_resume_marker();
    if(!strcmp(argv[2],"resume-unreadable"))return test_resume_unreadable();
    if(!strcmp(argv[2],"struct-assign-string"))return test_struct_assign_string();
    if(!strcmp(argv[2],"struct-assign-share"))return test_struct_assign_share();
    if(!strcmp(argv[2],"parts-load-failure"))return test_parts_load_failure();
    if(!strcmp(argv[2],"resume-write-fallback"))return test_resume_write_fallback();
    if(!strcmp(argv[2],"backlog-save"))return test_backlog_save();
    if(!strcmp(argv[2],"script-notice"))return test_script_notice();
    if(!strcmp(argv[2],"snapshot-thread"))return test_snapshot_thread();
    if(!strcmp(argv[2],"snapshot-thread-measure"))return test_snapshot_thread_measure();
    if(!strcmp(argv[2],"button-setters"))return test_button_setters();
    if(!strcmp(argv[2],"afa-search"))return test_afa_search();
    if(!strcmp(argv[2],"array-string-lookup"))return test_array_string_lookup();
    if(!strcmp(argv[2],"string-result-args"))return test_string_result_args();
    if(!strcmp(argv[2],"array-string-store"))return test_array_string_store();
    if(!strcmp(argv[2],"snapshot-pages"))return test_snapshot_pages();
    if(!strcmp(argv[2],"snapshot-pages-file"))return test_snapshot_pages_file();
    if(!strcmp(argv[2],"parts-copy"))return test_parts_copy();
    if(!strcmp(argv[2],"array-emptied"))return test_array_emptied();
    if(!strcmp(argv[2],"first-store"))return test_first_store();
    if(!strcmp(argv[2],"delegate-values"))return test_delegate_values();
    if(!strcmp(argv[2],"resume-prune"))return test_resume_prune();
    if(!strcmp(argv[2],"resume-prune-file"))return test_resume_prune_file();
    if(!strcmp(argv[2],"save-seed"))return test_save_seed();
    if(!strcmp(argv[2],"save-localgame"))return test_save_localgame();
    if(!strcmp(argv[2],"overload-shapes-str"))return test_overload_shapes_str();
    if(!strcmp(argv[2],"deleted-event")) {test_deleted_event();return 0;}
    if(!strcmp(argv[2],"heap-reuse")) {test_heap_reuse();return 0;}
    if(!strcmp(argv[2],"assignment"))return test_xassign_contract();
    if(!strcmp(argv[2],"observer")) {for(int i=0;i<20;i++)test_observer_chain();return live_slots()==0?0:78;}
    if(!strcmp(argv[2],"reentrancy")) {for(int i=0;i<20;i++)test_delegate_reentrancy();return 0;}
    int manager=alloc_struct(9);heap[global_page_slot].page->values[15].i=manager;
    call_method0(22325,manager);
    const int expected_types[]={AIN_ARRAY_STRUCT,AIN_ARRAY_INT,AIN_ARRAY_STRUCT,AIN_ARRAY_STRUCT};
    const int expected_structs[]={8,-1,531,531};
    for(int i=0;i<4;i++) {
        int slot=heap[manager].page->values[i].i;
        assert(slot>0 && heap_index_valid(slot) && heap[slot].page);
        struct page *array=heap[slot].page;
        assert(array->type==ARRAY_PAGE && array->a_type==expected_types[i]);
        assert(array->array.struct_type==expected_structs[i] && array->nr_vars==0 && array->array.rank==1);
        printf("METADATA member=%d type=%d struct=%d size=%d\n",i,array->a_type,array->array.struct_type,array->nr_vars);
    }
    if(!strcmp(argv[2],"array-reinit")) {
        int held[4];unsigned seq[4];
        for(int i=0;i<4;i++) {held[i]=heap[manager].page->values[i].i;seq[i]=heap[held[i]].seq;heap_ref(held[i]);}
        call_method0(22325,manager);
        for(int i=0;i<4;i++) {
            printf("REINIT held[%d]=%d ref=%d seq=%u original_seq=%u\n",i,held[i],HEAP_REF(held[i]),heap[held[i]].seq,seq[i]);fflush(stdout);
            assert(HEAP_REF(held[i])==1 && heap[held[i]].seq==seq[i] && heap[held[i]].page);
            assert(heap[held[i]].page->a_type==expected_types[i]);
            assert(heap[manager].page->values[i].i!=held[i]);
        }
        heap[global_page_slot].page->values[15].i=-1;heap_unref(manager);
        for(int i=0;i<4;i++)heap_unref(held[i]);
        assert(live_slots()==0);puts("REINIT PASS shared old arrays retain their external owner after original constructor reinitialization");return 0;
    }
    if(!strcmp(argv[2],"metadata")) {
        puts("METADATA TYPE PASS four original constructor arrays");
        for(int i=0;i<4;i++)printf("METADATA array_ref[%d]=%d\n",i,HEAP_REF(heap[manager].page->values[i].i));
        heap[global_page_slot].page->values[15].i=-1;heap_unref(manager);
        printf("METADATA teardown live=%zu (expected 0)\n",live_slots());
        return live_slots()==0?0:79;
    }
    if(!strcmp(argv[2],"click")) {test_click_chain(manager);heap[global_page_slot].page->values[15].i=-1;heap_unref(manager);assert(live_slots()==0);return 0;}
    const size_t manager_baseline=live_slots();
    for(int round=0;round<20;round++) {
        int a=alloc_struct(7);clock_ms=1000+round*1000;call_method0(420,a);
        assert(heap[a].page->values[0].i==0);
        int flags=heap[manager].page->values[1].i;
        int imps=heap[manager].page->values[0].i;
        assert(heap[flags].page && heap[flags].page->values[0].i==1);
        clock_ms+=7;call_method0(424,a);assert(stack_pop().i==7);
        clock_ms+=3;call_method0(424,a);assert(stack_pop().i==10);
        int b=alloc_struct(7);call_method0(420,b);assert(heap[b].page->values[0].i==1);
        unsigned long destroyed=calls[422];heap_unref(a);assert(calls[422]==destroyed+1);
        if(!heap[flags].page || HEAP_REF(flags)<=0) {
            printf("TIMER FAIL after first dtor: flags owner lost; ctor=%lu dtor=%lu flags_ref=%d; clock 7/10 ms previously passed\n",calls[420],calls[422],HEAP_REF(flags));fflush(stdout);return 77;
        }
        assert(heap[flags].page->nr_vars==2 && heap[flags].page->values[0].i==0 && heap[flags].page->values[1].i==1);
        int c=alloc_struct(7);call_method0(420,c);assert(heap[c].page->values[0].i==0);
        assert(heap[flags].page->nr_vars==2);
        call_method0(423,c);clock_ms+=5;call_method0(424,c);assert(stack_pop().i==5);
        heap_unref(c);heap_unref(b);assert(calls[422]==destroyed+3);
        assert(observer_fixture_array_size(flags)==0 && observer_fixture_array_size(imps)==0);
        printf("TIMER round=%d ctor=%lu dtor=%lu live=%zu baseline=%zu\n",round,calls[420],calls[422],live_slots(),manager_baseline);fflush(stdout);
        if(live_slots()!=manager_baseline) {puts("TIMER FAIL lifecycle behavior passed first round; remaining heap slots exceed baseline");return 77;}
    }
    heap[global_page_slot].page->values[15].i=-1;heap_unref(manager);
    assert(live_slots()==0);puts("TIMER PASS 60 constructors/destructors; clock, reset, hole reuse, GC, teardown live=0");
    return 0;
}
