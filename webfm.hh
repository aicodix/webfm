/*
WebUSB and WebAssembly RTL-SDR Example

Copyright 2019 Ahmet Inan <inan@aicodix.de>
*/

#pragma once

extern "C" {

__attribute__((visibility("default")))
void _start();

__attribute__((visibility("default")))
void toggle_rainbow();

__attribute__((visibility("default")))
void change_irate(int);

__attribute__((visibility("default")))
void change_orate(int);

__attribute__((visibility("default")))
void change_color(int);

__attribute__((visibility("default")))
void process_input();

__attribute__((visibility("default")))
int input_length();

__attribute__((visibility("default")))
unsigned char *input_pointer();

__attribute__((visibility("default")))
void consumed_output(int);

__attribute__((visibility("default")))
void tuned();

__attribute__((visibility("default")))
void change_rf_top(int);

__attribute__((visibility("default")))
void change_mpx_top(int);

__attribute__((visibility("default")))
int output_length();

__attribute__((visibility("default")))
int output_count();

__attribute__((visibility("default")))
float *output_pointer();

__attribute__((visibility("default")))
void change_region(int);

__attribute__((visibility("default")))
void change_type(int);

__attribute__((visibility("default")))
int blend_width();

__attribute__((visibility("default")))
int station_cutoff();

__attribute__((visibility("default")))
void set_shift(int);

__attribute__((visibility("default")))
void moved();

__attribute__((visibility("default")))
void set_view(int, int);

__attribute__((visibility("default")))
void expect_move(int, int);

__attribute__((visibility("default")))
void move_station(int);

__attribute__((visibility("default")))
void apply_moves(int);

__attribute__((visibility("default")))
int moves_arrived();

__attribute__((visibility("default")))
int rds_count_bits();

__attribute__((visibility("default")))
signed char *rds_pointer();

__attribute__((visibility("default")))
void rds_clear();

__attribute__((visibility("default")))
signed char *rds_block_pointer();

__attribute__((visibility("default")))
int rds_decode(int, int, int, int);

__attribute__((visibility("default")))
int scope_length();

__attribute__((visibility("default")))
int scope_width();

__attribute__((visibility("default")))
int scope_height();

__attribute__((visibility("default")))
int *scope_pointer();

__attribute__((visibility("default")))
int spectrum_length();

__attribute__((visibility("default")))
int spectrum_width();

__attribute__((visibility("default")))
int spectrum_height();

__attribute__((visibility("default")))
int *spectrum_pointer();

__attribute__((visibility("default")))
int spectrogram_length();

__attribute__((visibility("default")))
int spectrogram_width();

__attribute__((visibility("default")))
int spectrogram_height();

__attribute__((visibility("default")))
int *spectrogram_pointer();

__attribute__((visibility("default")))
int multiplex_length();

__attribute__((visibility("default")))
int multiplex_width();

__attribute__((visibility("default")))
int multiplex_height();

__attribute__((visibility("default")))
int * multiplex_pointer();

__attribute__((visibility("default")))
int constellation_length();

__attribute__((visibility("default")))
int constellation_width();

__attribute__((visibility("default")))
int constellation_height();

__attribute__((visibility("default")))
int * constellation_pointer();

__attribute__((visibility("default")))
int stereo_length();

__attribute__((visibility("default")))
int stereo_width();

__attribute__((visibility("default")))
int stereo_height();

__attribute__((visibility("default")))
int * stereo_pointer();

}

