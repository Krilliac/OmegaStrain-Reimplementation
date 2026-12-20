#include "omega/runtime/tactical_menu_image.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>

namespace omega::runtime {
namespace {
constexpr std::size_t kChannelsPerPixel = 4U;
constexpr std::size_t kMenuImageBytes =
    static_cast<std::size_t>(kTacticalMenuImageWidth) *
    kTacticalMenuImageHeight * kChannelsPerPixel;
constexpr int kCoverageAxisSamples = 4;
constexpr int kCoverageSamples = kCoverageAxisSamples * kCoverageAxisSamples;
constexpr float kPi = 3.14159265358979323846F;

struct Color {
  std::uint8_t red = 0U;
  std::uint8_t green = 0U;
  std::uint8_t blue = 0U;
  std::uint8_t alpha = 255U;
};

// Cohesive IPCA Agency tactical palette (mirrored cleanly inside omega_runtime).
constexpr Color kInk{234U, 244U, 252U, 255U};
constexpr Color kCyanBright{126U, 224U, 255U, 255U};
constexpr Color kElectricBlue{46U, 148U, 236U, 255U};
constexpr Color kElectricGlow{38U, 134U, 232U, 125U};
constexpr Color kIceDim{136U, 170U, 198U, 255U};
constexpr Color kIceFaint{64U, 114U, 152U, 170U};
constexpr Color kAmber{244U, 190U, 66U, 255U};
constexpr Color kAmberDim{168U, 126U, 44U, 215U};
constexpr Color kGreenOk{92U, 218U, 148U, 255U};
constexpr Color kPanelGlass{11U, 23U, 41U, 218U};
constexpr Color kPanelInset{8U, 17U, 31U, 228U};
constexpr Color kPanelEdge{44U, 118U, 178U, 200U};
constexpr Color kRowBg{14U, 29U, 50U, 205U};
constexpr Color kRowSelected{22U, 58U, 102U, 224U};
constexpr Color kShadow{2U, 6U, 14U, 165U};

struct Stroke {
  float x0 = 0.0F;
  float y0 = 0.0F;
  float x1 = 0.0F;
  float y1 = 0.0F;
};

struct Glyph {
  std::span<const Stroke> strokes;
  float advance = 1.0F;
};

// Project-authored monoline face. Coordinates are continuous normalized
// vectors, not bitmap cells; curves are deliberately faceted into short strokes
// for a restrained technical-drafting character.
constexpr Stroke kA[]{{0.05F, 1.0F, 0.5F, 0.0F},
                      {0.5F, 0.0F, 0.95F, 1.0F},
                      {0.23F, 0.61F, 0.77F, 0.61F}};
constexpr Stroke kB[]{{0.08F, 0.0F, 0.08F, 1.0F},  {0.08F, 0.0F, 0.64F, 0.0F},
                      {0.64F, 0.0F, 0.88F, 0.14F}, {0.88F, 0.14F, 0.88F, 0.36F},
                      {0.88F, 0.36F, 0.64F, 0.5F}, {0.08F, 0.5F, 0.67F, 0.5F},
                      {0.67F, 0.5F, 0.92F, 0.65F}, {0.92F, 0.65F, 0.92F, 0.86F},
                      {0.92F, 0.86F, 0.67F, 1.0F}, {0.67F, 1.0F, 0.08F, 1.0F}};
constexpr Stroke kC[]{{0.9F, 0.12F, 0.69F, 0.0F},  {0.69F, 0.0F, 0.27F, 0.0F},
                      {0.27F, 0.0F, 0.08F, 0.18F}, {0.08F, 0.18F, 0.08F, 0.82F},
                      {0.08F, 0.82F, 0.27F, 1.0F}, {0.27F, 1.0F, 0.69F, 1.0F},
                      {0.69F, 1.0F, 0.9F, 0.88F}};
constexpr Stroke kD[]{{0.08F, 0.0F, 0.08F, 1.0F}, {0.08F, 0.0F, 0.58F, 0.0F},
                      {0.58F, 0.0F, 0.9F, 0.25F}, {0.9F, 0.25F, 0.9F, 0.75F},
                      {0.9F, 0.75F, 0.58F, 1.0F}, {0.58F, 1.0F, 0.08F, 1.0F}};
constexpr Stroke kE[]{{0.08F, 0.0F, 0.08F, 1.0F},
                      {0.08F, 0.0F, 0.92F, 0.0F},
                      {0.08F, 0.5F, 0.73F, 0.5F},
                      {0.08F, 1.0F, 0.92F, 1.0F}};
constexpr Stroke kF[]{{0.08F, 0.0F, 0.08F, 1.0F},
                      {0.08F, 0.0F, 0.92F, 0.0F},
                      {0.08F, 0.5F, 0.73F, 0.5F}};
constexpr Stroke kG[]{{0.9F, 0.14F, 0.68F, 0.0F},  {0.68F, 0.0F, 0.27F, 0.0F},
                      {0.27F, 0.0F, 0.08F, 0.18F}, {0.08F, 0.18F, 0.08F, 0.82F},
                      {0.08F, 0.82F, 0.27F, 1.0F}, {0.27F, 1.0F, 0.9F, 1.0F},
                      {0.9F, 1.0F, 0.9F, 0.57F},   {0.9F, 0.57F, 0.55F, 0.57F}};
constexpr Stroke kH[]{{0.08F, 0.0F, 0.08F, 1.0F},
                      {0.92F, 0.0F, 0.92F, 1.0F},
                      {0.08F, 0.5F, 0.92F, 0.5F}};
constexpr Stroke kI[]{{0.17F, 0.0F, 0.83F, 0.0F},
                      {0.5F, 0.0F, 0.5F, 1.0F},
                      {0.17F, 1.0F, 0.83F, 1.0F}};
constexpr Stroke kJ[]{{0.14F, 0.0F, 0.9F, 0.0F},
                      {0.69F, 0.0F, 0.69F, 0.82F},
                      {0.69F, 0.82F, 0.53F, 1.0F},
                      {0.53F, 1.0F, 0.23F, 1.0F},
                      {0.23F, 1.0F, 0.08F, 0.82F}};
constexpr Stroke kK[]{{0.08F, 0.0F, 0.08F, 1.0F},
                      {0.9F, 0.0F, 0.08F, 0.62F},
                      {0.42F, 0.37F, 0.94F, 1.0F}};
constexpr Stroke kL[]{{0.08F, 0.0F, 0.08F, 1.0F}, {0.08F, 1.0F, 0.92F, 1.0F}};
constexpr Stroke kM[]{{0.05F, 1.0F, 0.05F, 0.0F},
                      {0.05F, 0.0F, 0.5F, 0.55F},
                      {0.5F, 0.55F, 0.95F, 0.0F},
                      {0.95F, 0.0F, 0.95F, 1.0F}};
constexpr Stroke kN[]{{0.08F, 1.0F, 0.08F, 0.0F},
                      {0.08F, 0.0F, 0.92F, 1.0F},
                      {0.92F, 1.0F, 0.92F, 0.0F}};
constexpr Stroke kO[]{{0.28F, 0.0F, 0.72F, 0.0F}, {0.72F, 0.0F, 0.92F, 0.2F},
                      {0.92F, 0.2F, 0.92F, 0.8F}, {0.92F, 0.8F, 0.72F, 1.0F},
                      {0.72F, 1.0F, 0.28F, 1.0F}, {0.28F, 1.0F, 0.08F, 0.8F},
                      {0.08F, 0.8F, 0.08F, 0.2F}, {0.08F, 0.2F, 0.28F, 0.0F}};
constexpr Stroke kP[]{
    {0.08F, 1.0F, 0.08F, 0.0F},  {0.08F, 0.0F, 0.65F, 0.0F},
    {0.65F, 0.0F, 0.9F, 0.17F},  {0.9F, 0.17F, 0.9F, 0.36F},
    {0.9F, 0.36F, 0.65F, 0.52F}, {0.65F, 0.52F, 0.08F, 0.52F}};
constexpr Stroke kQ[]{{0.28F, 0.0F, 0.72F, 0.0F},  {0.72F, 0.0F, 0.92F, 0.2F},
                      {0.92F, 0.2F, 0.92F, 0.8F},  {0.92F, 0.8F, 0.72F, 1.0F},
                      {0.72F, 1.0F, 0.28F, 1.0F},  {0.28F, 1.0F, 0.08F, 0.8F},
                      {0.08F, 0.8F, 0.08F, 0.2F},  {0.08F, 0.2F, 0.28F, 0.0F},
                      {0.58F, 0.68F, 0.98F, 1.08F}};
constexpr Stroke kR[]{{0.08F, 1.0F, 0.08F, 0.0F},  {0.08F, 0.0F, 0.65F, 0.0F},
                      {0.65F, 0.0F, 0.9F, 0.17F},  {0.9F, 0.17F, 0.9F, 0.36F},
                      {0.9F, 0.36F, 0.65F, 0.52F}, {0.65F, 0.52F, 0.08F, 0.52F},
                      {0.57F, 0.52F, 0.96F, 1.0F}};
constexpr Stroke kS[]{
    {0.9F, 0.14F, 0.7F, 0.0F},    {0.7F, 0.0F, 0.27F, 0.0F},
    {0.27F, 0.0F, 0.08F, 0.17F},  {0.08F, 0.17F, 0.08F, 0.38F},
    {0.08F, 0.38F, 0.29F, 0.51F}, {0.29F, 0.51F, 0.72F, 0.51F},
    {0.72F, 0.51F, 0.92F, 0.65F}, {0.92F, 0.65F, 0.92F, 0.84F},
    {0.92F, 0.84F, 0.71F, 1.0F},  {0.71F, 1.0F, 0.27F, 1.0F},
    {0.27F, 1.0F, 0.07F, 0.86F}};
constexpr Stroke kT[]{{0.05F, 0.0F, 0.95F, 0.0F}, {0.5F, 0.0F, 0.5F, 1.0F}};
constexpr Stroke kU[]{{0.08F, 0.0F, 0.08F, 0.8F},
                      {0.08F, 0.8F, 0.27F, 1.0F},
                      {0.27F, 1.0F, 0.73F, 1.0F},
                      {0.73F, 1.0F, 0.92F, 0.8F},
                      {0.92F, 0.8F, 0.92F, 0.0F}};
constexpr Stroke kV[]{{0.05F, 0.0F, 0.5F, 1.0F}, {0.5F, 1.0F, 0.95F, 0.0F}};
constexpr Stroke kW[]{{0.03F, 0.0F, 0.22F, 1.0F},
                      {0.22F, 1.0F, 0.5F, 0.55F},
                      {0.5F, 0.55F, 0.78F, 1.0F},
                      {0.78F, 1.0F, 0.97F, 0.0F}};
constexpr Stroke kX[]{{0.06F, 0.0F, 0.94F, 1.0F}, {0.94F, 0.0F, 0.06F, 1.0F}};
constexpr Stroke kY[]{{0.05F, 0.0F, 0.5F, 0.52F},
                      {0.95F, 0.0F, 0.5F, 0.52F},
                      {0.5F, 0.52F, 0.5F, 1.0F}};
constexpr Stroke kZ[]{{0.06F, 0.0F, 0.94F, 0.0F},
                      {0.94F, 0.0F, 0.06F, 1.0F},
                      {0.06F, 1.0F, 0.94F, 1.0F}};

constexpr Stroke k0[]{{0.28F, 0.0F, 0.72F, 0.0F},  {0.72F, 0.0F, 0.9F, 0.2F},
                      {0.9F, 0.2F, 0.9F, 0.8F},    {0.9F, 0.8F, 0.72F, 1.0F},
                      {0.72F, 1.0F, 0.28F, 1.0F},  {0.28F, 1.0F, 0.1F, 0.8F},
                      {0.1F, 0.8F, 0.1F, 0.2F},    {0.1F, 0.2F, 0.28F, 0.0F},
                      {0.25F, 0.82F, 0.75F, 0.18F}};
constexpr Stroke k1[]{{0.25F, 0.22F, 0.5F, 0.0F},
                      {0.5F, 0.0F, 0.5F, 1.0F},
                      {0.22F, 1.0F, 0.8F, 1.0F}};
constexpr Stroke k2[]{{0.1F, 0.2F, 0.28F, 0.0F}, {0.28F, 0.0F, 0.72F, 0.0F},
                      {0.72F, 0.0F, 0.9F, 0.2F}, {0.9F, 0.2F, 0.9F, 0.36F},
                      {0.9F, 0.36F, 0.1F, 1.0F}, {0.1F, 1.0F, 0.94F, 1.0F}};
constexpr Stroke k3[]{
    {0.1F, 0.12F, 0.29F, 0.0F},   {0.29F, 0.0F, 0.72F, 0.0F},
    {0.72F, 0.0F, 0.91F, 0.18F},  {0.91F, 0.18F, 0.91F, 0.36F},
    {0.91F, 0.36F, 0.68F, 0.5F},  {0.68F, 0.5F, 0.91F, 0.64F},
    {0.91F, 0.64F, 0.91F, 0.82F}, {0.91F, 0.82F, 0.72F, 1.0F},
    {0.72F, 1.0F, 0.28F, 1.0F},   {0.28F, 1.0F, 0.08F, 0.87F}};
constexpr Stroke k4[]{{0.73F, 1.0F, 0.73F, 0.0F},
                      {0.73F, 0.0F, 0.08F, 0.68F},
                      {0.08F, 0.68F, 0.94F, 0.68F}};
constexpr Stroke k5[]{
    {0.91F, 0.0F, 0.15F, 0.0F},   {0.15F, 0.0F, 0.15F, 0.48F},
    {0.15F, 0.48F, 0.72F, 0.48F}, {0.72F, 0.48F, 0.91F, 0.65F},
    {0.91F, 0.65F, 0.91F, 0.82F}, {0.91F, 0.82F, 0.72F, 1.0F},
    {0.72F, 1.0F, 0.28F, 1.0F},   {0.28F, 1.0F, 0.08F, 0.87F}};
constexpr Stroke k6[]{{0.87F, 0.1F, 0.7F, 0.0F},  {0.7F, 0.0F, 0.3F, 0.0F},
                      {0.3F, 0.0F, 0.1F, 0.22F},  {0.1F, 0.22F, 0.1F, 0.8F},
                      {0.1F, 0.8F, 0.3F, 1.0F},   {0.3F, 1.0F, 0.7F, 1.0F},
                      {0.7F, 1.0F, 0.9F, 0.8F},   {0.9F, 0.8F, 0.9F, 0.62F},
                      {0.9F, 0.62F, 0.7F, 0.45F}, {0.7F, 0.45F, 0.1F, 0.45F}};
constexpr Stroke k7[]{{0.08F, 0.0F, 0.94F, 0.0F}, {0.94F, 0.0F, 0.32F, 1.0F}};
constexpr Stroke k8[]{{0.28F, 0.0F, 0.72F, 0.0F}, {0.72F, 0.0F, 0.9F, 0.18F},
                      {0.9F, 0.18F, 0.9F, 0.34F}, {0.9F, 0.34F, 0.7F, 0.5F},
                      {0.7F, 0.5F, 0.3F, 0.5F},   {0.3F, 0.5F, 0.1F, 0.34F},
                      {0.1F, 0.34F, 0.1F, 0.18F}, {0.1F, 0.18F, 0.28F, 0.0F},
                      {0.3F, 0.5F, 0.1F, 0.66F},  {0.1F, 0.66F, 0.1F, 0.82F},
                      {0.1F, 0.82F, 0.28F, 1.0F}, {0.28F, 1.0F, 0.72F, 1.0F},
                      {0.72F, 1.0F, 0.9F, 0.82F}, {0.9F, 0.82F, 0.9F, 0.66F},
                      {0.9F, 0.66F, 0.7F, 0.5F}};
constexpr Stroke k9[]{{0.9F, 0.55F, 0.3F, 0.55F}, {0.3F, 0.55F, 0.1F, 0.38F},
                      {0.1F, 0.38F, 0.1F, 0.2F},  {0.1F, 0.2F, 0.3F, 0.0F},
                      {0.3F, 0.0F, 0.7F, 0.0F},   {0.7F, 0.0F, 0.9F, 0.2F},
                      {0.9F, 0.2F, 0.9F, 0.78F},  {0.9F, 0.78F, 0.7F, 1.0F},
                      {0.7F, 1.0F, 0.3F, 1.0F},   {0.3F, 1.0F, 0.13F, 0.9F}};

constexpr Stroke kHyphen[]{{0.08F, 0.52F, 0.92F, 0.52F}};
constexpr Stroke kSlash[]{{0.08F, 1.0F, 0.92F, 0.0F}};
constexpr Stroke kBackslash[]{{0.08F, 0.0F, 0.92F, 1.0F}};
constexpr Stroke kPeriod[]{{0.48F, 0.94F, 0.52F, 0.94F}};
constexpr Stroke kComma[]{{0.52F, 0.89F, 0.42F, 1.08F}};
constexpr Stroke kColon[]{{0.48F, 0.28F, 0.52F, 0.28F},
                          {0.48F, 0.78F, 0.52F, 0.78F}};
constexpr Stroke kSemicolon[]{{0.48F, 0.28F, 0.52F, 0.28F},
                              {0.52F, 0.72F, 0.42F, 1.02F}};
constexpr Stroke kApostrophe[]{{0.52F, 0.0F, 0.44F, 0.24F}};
constexpr Stroke kQuote[]{{0.32F, 0.0F, 0.26F, 0.23F},
                          {0.7F, 0.0F, 0.64F, 0.23F}};
constexpr Stroke kExclamation[]{{0.5F, 0.0F, 0.5F, 0.72F},
                                {0.48F, 0.94F, 0.52F, 0.94F}};
constexpr Stroke kQuestion[]{
    {0.12F, 0.2F, 0.3F, 0.0F},   {0.3F, 0.0F, 0.68F, 0.0F},
    {0.68F, 0.0F, 0.88F, 0.18F}, {0.88F, 0.18F, 0.88F, 0.35F},
    {0.88F, 0.35F, 0.5F, 0.58F}, {0.5F, 0.58F, 0.5F, 0.72F},
    {0.48F, 0.94F, 0.52F, 0.94F}};
constexpr Stroke kPlus[]{{0.08F, 0.5F, 0.92F, 0.5F}, {0.5F, 0.1F, 0.5F, 0.9F}};
constexpr Stroke kEquals[]{{0.12F, 0.36F, 0.88F, 0.36F},
                           {0.12F, 0.66F, 0.88F, 0.66F}};
constexpr Stroke kUnderscore[]{{0.05F, 1.05F, 0.95F, 1.05F}};
constexpr Stroke kLeftParen[]{{0.65F, 0.0F, 0.38F, 0.18F},
                              {0.38F, 0.18F, 0.3F, 0.5F},
                              {0.3F, 0.5F, 0.38F, 0.82F},
                              {0.38F, 0.82F, 0.65F, 1.0F}};
constexpr Stroke kRightParen[]{{0.35F, 0.0F, 0.62F, 0.18F},
                               {0.62F, 0.18F, 0.7F, 0.5F},
                               {0.7F, 0.5F, 0.62F, 0.82F},
                               {0.62F, 0.82F, 0.35F, 1.0F}};
constexpr Stroke kLeftBracket[]{{0.68F, 0.0F, 0.32F, 0.0F},
                                {0.32F, 0.0F, 0.32F, 1.0F},
                                {0.32F, 1.0F, 0.68F, 1.0F}};
constexpr Stroke kRightBracket[]{{0.32F, 0.0F, 0.68F, 0.0F},
                                 {0.68F, 0.0F, 0.68F, 1.0F},
                                 {0.68F, 1.0F, 0.32F, 1.0F}};
constexpr Stroke kHash[]{{0.3F, 0.0F, 0.22F, 1.0F},
                         {0.72F, 0.0F, 0.64F, 1.0F},
                         {0.08F, 0.36F, 0.9F, 0.36F},
                         {0.04F, 0.68F, 0.86F, 0.68F}};
constexpr Stroke kAmpersand[]{
    {0.84F, 0.28F, 0.7F, 0.0F},   {0.7F, 0.0F, 0.37F, 0.0F},
    {0.37F, 0.0F, 0.2F, 0.18F},   {0.2F, 0.18F, 0.2F, 0.34F},
    {0.2F, 0.34F, 0.86F, 1.0F},   {0.86F, 1.0F, 0.7F, 0.74F},
    {0.7F, 0.74F, 0.42F, 1.0F},   {0.42F, 1.0F, 0.18F, 0.82F},
    {0.18F, 0.82F, 0.18F, 0.66F}, {0.18F, 0.66F, 0.86F, 0.23F}};
constexpr Stroke kPipe[]{{0.5F, 0.0F, 0.5F, 1.0F}};
constexpr Stroke kLess[]{{0.82F, 0.14F, 0.18F, 0.5F},
                         {0.18F, 0.5F, 0.82F, 0.86F}};
constexpr Stroke kGreater[]{{0.18F, 0.14F, 0.82F, 0.5F},
                            {0.82F, 0.5F, 0.18F, 0.86F}};
constexpr Stroke kPercent[]{{0.14F, 0.94F, 0.86F, 0.06F},
                            {0.2F, 0.16F, 0.32F, 0.16F},
                            {0.32F, 0.16F, 0.32F, 0.3F},
                            {0.32F, 0.3F, 0.2F, 0.3F},
                            {0.2F, 0.3F, 0.2F, 0.16F},
                            {0.68F, 0.7F, 0.8F, 0.7F},
                            {0.8F, 0.7F, 0.8F, 0.84F},
                            {0.8F, 0.84F, 0.68F, 0.84F},
                            {0.68F, 0.84F, 0.68F, 0.7F}};

template <std::size_t Size>
[[nodiscard]] constexpr Glyph MakeGlyph(const Stroke (&strokes)[Size],
                                        const float advance = 1.0F) noexcept {
  return Glyph{.strokes = strokes, .advance = advance};
}

[[nodiscard]] Glyph FindGlyph(char character) noexcept {
  if (character >= 'a' && character <= 'z')
    character = static_cast<char>(character - 'a' + 'A');
  switch (character) {
  case 'A': return MakeGlyph(kA);
  case 'B': return MakeGlyph(kB);
  case 'C': return MakeGlyph(kC);
  case 'D': return MakeGlyph(kD);
  case 'E': return MakeGlyph(kE);
  case 'F': return MakeGlyph(kF);
  case 'G': return MakeGlyph(kG);
  case 'H': return MakeGlyph(kH);
  case 'I': return MakeGlyph(kI, 0.72F);
  case 'J': return MakeGlyph(kJ);
  case 'K': return MakeGlyph(kK);
  case 'L': return MakeGlyph(kL);
  case 'M': return MakeGlyph(kM, 1.16F);
  case 'N': return MakeGlyph(kN);
  case 'O': return MakeGlyph(kO);
  case 'P': return MakeGlyph(kP);
  case 'Q': return MakeGlyph(kQ);
  case 'R': return MakeGlyph(kR);
  case 'S': return MakeGlyph(kS);
  case 'T': return MakeGlyph(kT);
  case 'U': return MakeGlyph(kU);
  case 'V': return MakeGlyph(kV);
  case 'W': return MakeGlyph(kW, 1.18F);
  case 'X': return MakeGlyph(kX);
  case 'Y': return MakeGlyph(kY);
  case 'Z': return MakeGlyph(kZ);
  case '0': return MakeGlyph(k0);
  case '1': return MakeGlyph(k1, 0.8F);
  case '2': return MakeGlyph(k2);
  case '3': return MakeGlyph(k3);
  case '4': return MakeGlyph(k4);
  case '5': return MakeGlyph(k5);
  case '6': return MakeGlyph(k6);
  case '7': return MakeGlyph(k7);
  case '8': return MakeGlyph(k8);
  case '9': return MakeGlyph(k9);
  case '-': return MakeGlyph(kHyphen, 0.8F);
  case '/': return MakeGlyph(kSlash, 0.82F);
  case '\\': return MakeGlyph(kBackslash, 0.82F);
  case '.': return MakeGlyph(kPeriod, 0.48F);
  case ',': return MakeGlyph(kComma, 0.48F);
  case ':': return MakeGlyph(kColon, 0.5F);
  case ';': return MakeGlyph(kSemicolon, 0.5F);
  case '\'': return MakeGlyph(kApostrophe, 0.45F);
  case '"': return MakeGlyph(kQuote, 0.62F);
  case '!': return MakeGlyph(kExclamation, 0.5F);
  case '?': return MakeGlyph(kQuestion);
  case '+': return MakeGlyph(kPlus);
  case '=': return MakeGlyph(kEquals);
  case '_': return MakeGlyph(kUnderscore);
  case '(': return MakeGlyph(kLeftParen, 0.62F);
  case ')': return MakeGlyph(kRightParen, 0.62F);
  case '[': return MakeGlyph(kLeftBracket, 0.62F);
  case ']': return MakeGlyph(kRightBracket, 0.62F);
  case '#': return MakeGlyph(kHash);
  case '&': return MakeGlyph(kAmpersand);
  case '|': return MakeGlyph(kPipe, 0.56F);
  case '<': return MakeGlyph(kLess, 0.82F);
  case '>': return MakeGlyph(kGreater, 0.82F);
  case '%': return MakeGlyph(kPercent);
  case ' ': return Glyph{.strokes = {}, .advance = 0.72F};
  default: return MakeGlyph(kQuestion);
  }
}

[[nodiscard]] std::uint8_t ClampByte(const float value) noexcept {
  if (value <= 0.0F)
    return 0U;
  if (value >= 255.0F)
    return 255U;
  return static_cast<std::uint8_t>(value + 0.5F);
}

[[nodiscard]] Color WithAlpha(const Color color,
                              const std::uint8_t alpha) noexcept {
  return Color{color.red, color.green, color.blue, alpha};
}

[[nodiscard]] Color LerpColor(const Color a, const Color b,
                              const float t) noexcept {
  const float u = std::clamp(t, 0.0F, 1.0F);
  return Color{
      .red = ClampByte(static_cast<float>(a.red) +
                       (static_cast<float>(b.red) - static_cast<float>(a.red)) *
                           u),
      .green = ClampByte(
          static_cast<float>(a.green) +
          (static_cast<float>(b.green) - static_cast<float>(a.green)) * u),
      .blue = ClampByte(
          static_cast<float>(a.blue) +
          (static_cast<float>(b.blue) - static_cast<float>(a.blue)) * u),
      .alpha = ClampByte(
          static_cast<float>(a.alpha) +
          (static_cast<float>(b.alpha) - static_cast<float>(a.alpha)) * u),
  };
}

[[nodiscard]] std::uint8_t ChannelAt(const DebugImage &image,
                                     const std::size_t offset) noexcept {
  return std::to_integer<std::uint8_t>(image.rgba8_pixels[offset]);
}

void SetOpaquePixel(DebugImage &image, const std::uint32_t x,
                    const std::uint32_t y, const Color color) noexcept {
  const std::size_t offset =
      (static_cast<std::size_t>(y) * image.width + x) * kChannelsPerPixel;
  image.rgba8_pixels[offset] = std::byte{color.red};
  image.rgba8_pixels[offset + 1U] = std::byte{color.green};
  image.rgba8_pixels[offset + 2U] = std::byte{color.blue};
  image.rgba8_pixels[offset + 3U] = std::byte{255U};
}

// All destinations are opaque. Coverage and straight source alpha are combined
// before one bounded integer source-over operation, so partially covered
// strokes cannot leave hidden RGB or invalid alpha behind for a later GPU
// upload.
void BlendPixel(DebugImage &image, const int x, const int y, const Color color,
                const int covered_samples = kCoverageSamples) noexcept {
  if (x < 0 || y < 0 || x >= static_cast<int>(image.width) ||
      y >= static_cast<int>(image.height) || covered_samples <= 0)
    return;

  const std::uint32_t samples = static_cast<std::uint32_t>(
      std::clamp(covered_samples, 0, kCoverageSamples));
  const std::uint32_t effective_alpha =
      (static_cast<std::uint32_t>(color.alpha) * samples +
       kCoverageSamples / 2U) /
      kCoverageSamples;
  if (effective_alpha == 0U)
    return;
  const std::size_t offset = (static_cast<std::size_t>(y) * image.width +
                              static_cast<std::uint32_t>(x)) *
                             kChannelsPerPixel;
  const std::array source{color.red, color.green, color.blue};
  for (std::size_t channel = 0; channel < source.size(); ++channel) {
    const std::uint32_t destination = ChannelAt(image, offset + channel);
    const std::uint32_t blended =
        (static_cast<std::uint32_t>(source[channel]) * effective_alpha +
         destination * (255U - effective_alpha) + 127U) /
        255U;
    image.rgba8_pixels[offset + channel] =
        std::byte{static_cast<std::uint8_t>(blended)};
  }
  image.rgba8_pixels[offset + 3U] = std::byte{255U};
}

void BlendPixelCoverage(DebugImage &image, const int x, const int y,
                        const Color color, const float coverage) noexcept {
  if (x < 0 || y < 0 || x >= static_cast<int>(image.width) ||
      y >= static_cast<int>(image.height) || coverage <= 1.0e-4F)
    return;
  const std::uint32_t effective_alpha = static_cast<std::uint32_t>(
      ClampByte(static_cast<float>(color.alpha) * std::clamp(coverage, 0.0F, 1.0F)));
  if (effective_alpha == 0U)
    return;
  const std::size_t offset = (static_cast<std::size_t>(y) * image.width +
                              static_cast<std::uint32_t>(x)) *
                             kChannelsPerPixel;
  const std::array source{color.red, color.green, color.blue};
  for (std::size_t channel = 0; channel < source.size(); ++channel) {
    const std::uint32_t destination = ChannelAt(image, offset + channel);
    const std::uint32_t blended =
        (static_cast<std::uint32_t>(source[channel]) * effective_alpha +
         destination * (255U - effective_alpha) + 127U) /
        255U;
    image.rgba8_pixels[offset + channel] =
        std::byte{static_cast<std::uint8_t>(blended)};
  }
  image.rgba8_pixels[offset + 3U] = std::byte{255U};
}

// Deep-navy IPCA atmospheric backdrop with off-center radial spotlight,
// tactical blueprint grid, subtle scanlines, and soft edge vignette.
void FillBackground(DebugImage &image) noexcept {
  const float fw = static_cast<float>(image.width);
  const float fh = static_cast<float>(image.height);
  const float spot_x = fw * 0.30F;
  const float spot_y = fh * 0.44F;
  const float inv_spot_rx = 1.0F / (fw * 0.56F);
  const float inv_spot_ry = 1.0F / (fh * 0.62F);
  const float inv_hw = 2.0F / fw;
  const float inv_hh = 2.0F / fh;

  for (std::uint32_t y = 0; y < image.height; ++y) {
    const float fy = static_cast<float>(y) + 0.5F;
    const float sy = (fy - spot_y) * inv_spot_ry;
    const float sy2 = sy * sy;
    const float ny = fy * inv_hh - 1.0F;
    const float ny2 = ny * ny;
    const bool scanline = (y % 3U) == 0U;
    const bool major_y = (y % 96U) == 0U;
    const bool minor_y = (y % 48U) == 0U;
    const float vert = fy / fh;

    for (std::uint32_t x = 0; x < image.width; ++x) {
      const float fx = static_cast<float>(x) + 0.5F;
      const float sx = (fx - spot_x) * inv_spot_rx;
      const float spot = std::max(0.0F, 1.0F - (sx * sx + sy2));
      const float glow = spot * spot;

      const float nx = fx * inv_hw - 1.0F;
      const float vig = std::clamp(0.42F * (nx * nx + ny2), 0.0F, 0.55F);

      const bool major_grid = major_y || (x % 96U) == 0U;
      const bool minor_grid = minor_y || (x % 48U) == 0U;
      const float grid_add = major_grid ? 6.0F : (minor_grid ? 2.5F : 0.0F);
      const float scan_mul = scanline ? 0.90F : 1.0F;

      const float r = ((5.0F + vert * 3.0F + glow * 11.0F + grid_add * 0.6F) *
                       (1.0F - vig)) *
                      scan_mul;
      const float g = ((12.0F + vert * 5.0F + glow * 26.0F + grid_add * 1.1F) *
                       (1.0F - vig)) *
                      scan_mul;
      const float b = ((23.0F + vert * 9.0F + glow * 44.0F + grid_add * 1.8F) *
                       (1.0F - vig)) *
                      scan_mul;
      SetOpaquePixel(image, x, y,
                     Color{.red = ClampByte(r),
                           .green = ClampByte(g),
                           .blue = ClampByte(b)});
    }
  }
}

void FillRect(DebugImage &image, const int x, const int y, const int width,
              const int height, const Color color) noexcept {
  if (width <= 0 || height <= 0)
    return;
  const int left = std::clamp(x, 0, static_cast<int>(image.width));
  const int top = std::clamp(y, 0, static_cast<int>(image.height));
  const std::int64_t raw_right = static_cast<std::int64_t>(x) + width;
  const std::int64_t raw_bottom = static_cast<std::int64_t>(y) + height;
  const int right = static_cast<int>(std::clamp<std::int64_t>(
      raw_right, 0, static_cast<std::int64_t>(image.width)));
  const int bottom = static_cast<int>(std::clamp<std::int64_t>(
      raw_bottom, 0, static_cast<std::int64_t>(image.height)));
  for (int row = top; row < bottom; ++row) {
    for (int column = left; column < right; ++column)
      BlendPixel(image, column, row, color);
  }
}

void FillRoundedRect(DebugImage &image, const float x, const float y,
                     const float width, const float height, const float radius,
                     const Color fill_color,
                     const Color border_color = Color{0U, 0U, 0U, 0U},
                     const float border_width = 0.0F) noexcept {
  if (width <= 0.0F || height <= 0.0F)
    return;
  const float hw = width * 0.5F;
  const float hh = height * 0.5F;
  const float r = std::clamp(radius, 0.0F, std::min(hw, hh));
  const float cx = x + hw;
  const float cy = y + hh;
  const float qx_base = hw - r;
  const float qy_base = hh - r;

  const int min_x = std::max(0, static_cast<int>(std::floor(x - 1.5F)));
  const int min_y = std::max(0, static_cast<int>(std::floor(y - 1.5F)));
  const int max_x = std::min(static_cast<int>(image.width) - 1,
                             static_cast<int>(std::ceil(x + width + 1.5F)));
  const int max_y = std::min(static_cast<int>(image.height) - 1,
                             static_cast<int>(std::ceil(y + height + 1.5F)));

  for (int py = min_y; py <= max_y; ++py) {
    const float dy = std::fabs((static_cast<float>(py) + 0.5F) - cy) - qy_base;
    for (int px = min_x; px <= max_x; ++px) {
      const float dx =
          std::fabs((static_cast<float>(px) + 0.5F) - cx) - qx_base;
      const float out_dx = std::max(dx, 0.0F);
      const float out_dy = std::max(dy, 0.0F);
      const float dist = std::sqrt(out_dx * out_dx + out_dy * out_dy) +
                         std::min(std::max(dx, dy), 0.0F) - r;
      const float outer_cov = std::clamp(0.5F - dist, 0.0F, 1.0F);
      if (outer_cov <= 0.0F)
        continue;
      if (fill_color.alpha > 0U)
        BlendPixelCoverage(image, px, py, fill_color, outer_cov);
      if (border_width > 0.0F && border_color.alpha > 0U) {
        const float inner_cov =
            std::clamp(0.5F - (dist + border_width), 0.0F, 1.0F);
        const float ring_cov = std::max(0.0F, outer_cov - inner_cov);
        if (ring_cov > 0.0F)
          BlendPixelCoverage(image, px, py, border_color, ring_cov);
      }
    }
  }
}

void DrawCircleRing(DebugImage &image, const float cx, const float cy,
                    const float radius, const float stroke_width,
                    const Color core_color,
                    const Color glow_color = Color{0U, 0U, 0U, 0U},
                    const float glow_radius = 0.0F) noexcept {
  if (radius <= 0.0F)
    return;
  const float half_stroke = std::max(0.45F, stroke_width * 0.5F);
  const float extent = radius + half_stroke + std::max(0.0F, glow_radius) + 1.5F;
  const int min_x = std::max(0, static_cast<int>(std::floor(cx - extent)));
  const int min_y = std::max(0, static_cast<int>(std::floor(cy - extent)));
  const int max_x = std::min(static_cast<int>(image.width) - 1,
                             static_cast<int>(std::ceil(cx + extent)));
  const int max_y = std::min(static_cast<int>(image.height) - 1,
                             static_cast<int>(std::ceil(cy + extent)));
  for (int py = min_y; py <= max_y; ++py) {
    const float dy = (static_cast<float>(py) + 0.5F) - cy;
    for (int px = min_x; px <= max_x; ++px) {
      const float dx = (static_cast<float>(px) + 0.5F) - cx;
      const float ring_dist = std::fabs(std::sqrt(dx * dx + dy * dy) - radius);
      if (glow_radius > 0.0F && glow_color.alpha > 0U &&
          ring_dist < half_stroke + glow_radius) {
        const float g =
            1.0F - std::clamp((ring_dist - half_stroke) / glow_radius, 0.0F, 1.0F);
        BlendPixelCoverage(image, px, py, glow_color, g * g);
      }
      const float cov = std::clamp(half_stroke + 0.55F - ring_dist, 0.0F, 1.0F);
      if (cov > 0.0F)
        BlendPixelCoverage(image, px, py, core_color, cov);
    }
  }
}

void DrawFilledCircle(DebugImage &image, const float cx, const float cy,
                      const float radius, const Color color) noexcept {
  if (radius <= 0.0F || color.alpha == 0U)
    return;
  const int min_x = std::max(0, static_cast<int>(std::floor(cx - radius - 1.5F)));
  const int min_y = std::max(0, static_cast<int>(std::floor(cy - radius - 1.5F)));
  const int max_x = std::min(static_cast<int>(image.width) - 1,
                             static_cast<int>(std::ceil(cx + radius + 1.5F)));
  const int max_y = std::min(static_cast<int>(image.height) - 1,
                             static_cast<int>(std::ceil(cy + radius + 1.5F)));
  for (int py = min_y; py <= max_y; ++py) {
    const float dy = (static_cast<float>(py) + 0.5F) - cy;
    for (int px = min_x; px <= max_x; ++px) {
      const float dx = (static_cast<float>(px) + 0.5F) - cx;
      const float dist = std::sqrt(dx * dx + dy * dy) - radius;
      const float cov = std::clamp(0.5F - dist, 0.0F, 1.0F);
      if (cov > 0.0F)
        BlendPixelCoverage(image, px, py, color, cov);
    }
  }
}

[[nodiscard]] float SegmentDistanceSquared(const float x, const float y,
                                           const float x0, const float y0,
                                           const float x1,
                                           const float y1) noexcept {
  const float delta_x = x1 - x0;
  const float delta_y = y1 - y0;
  const float length_squared = delta_x * delta_x + delta_y * delta_y;
  if (length_squared <= std::numeric_limits<float>::epsilon()) {
    const float point_x = x - x0;
    const float point_y = y - y0;
    return point_x * point_x + point_y * point_y;
  }
  const float projection = std::clamp(
      ((x - x0) * delta_x + (y - y0) * delta_y) / length_squared, 0.0F, 1.0F);
  const float nearest_x = x0 + projection * delta_x;
  const float nearest_y = y0 + projection * delta_y;
  const float distance_x = x - nearest_x;
  const float distance_y = y - nearest_y;
  return distance_x * distance_x + distance_y * distance_y;
}

void DrawAntialiasedStroke(DebugImage &image, const float x0, const float y0,
                           const float x1, const float y1, const float radius,
                           const Color color) noexcept {
  const int raw_left =
      static_cast<int>(std::floor(std::min(x0, x1) - radius - 1.0F));
  const int raw_top =
      static_cast<int>(std::floor(std::min(y0, y1) - radius - 1.0F));
  const int raw_right =
      static_cast<int>(std::ceil(std::max(x0, x1) + radius + 1.0F));
  const int raw_bottom =
      static_cast<int>(std::ceil(std::max(y0, y1) + radius + 1.0F));
  const int left = std::clamp(raw_left, 0, static_cast<int>(image.width));
  const int top = std::clamp(raw_top, 0, static_cast<int>(image.height));
  const int right = std::clamp(raw_right, 0, static_cast<int>(image.width));
  const int bottom = std::clamp(raw_bottom, 0, static_cast<int>(image.height));
  const float radius_squared = radius * radius;
  constexpr float reciprocal_samples =
      1.0F / static_cast<float>(kCoverageAxisSamples);
  for (int y = top; y < bottom; ++y) {
    for (int x = left; x < right; ++x) {
      int covered = 0;
      for (int sample_y = 0; sample_y < kCoverageAxisSamples; ++sample_y) {
        const float position_y =
            static_cast<float>(y) +
            (static_cast<float>(sample_y) + 0.5F) * reciprocal_samples;
        for (int sample_x = 0; sample_x < kCoverageAxisSamples; ++sample_x) {
          const float position_x =
              static_cast<float>(x) +
              (static_cast<float>(sample_x) + 0.5F) * reciprocal_samples;
          if (SegmentDistanceSquared(position_x, position_y, x0, y0, x1, y1) <=
              radius_squared)
            ++covered;
        }
      }
      BlendPixel(image, x, y, color, covered);
    }
  }
}

void DrawGlowingLine(DebugImage &image, const float x0, const float y0,
                     const float x1, const float y1, const float thickness,
                     const Color color,
                     const Color glow_color = Color{0U, 0U, 0U, 0U},
                     const float glow_radius = 0.0F) noexcept {
  const float half_w = std::max(0.45F, thickness * 0.5F);
  const float pad = half_w + std::max(0.0F, glow_radius) + 1.5F;
  const int min_x = std::max(0, static_cast<int>(std::floor(std::min(x0, x1) - pad)));
  const int min_y = std::max(0, static_cast<int>(std::floor(std::min(y0, y1) - pad)));
  const int max_x = std::min(static_cast<int>(image.width) - 1,
                             static_cast<int>(std::ceil(std::max(x0, x1) + pad)));
  const int max_y = std::min(static_cast<int>(image.height) - 1,
                             static_cast<int>(std::ceil(std::max(y0, y1) + pad)));
  for (int py = min_y; py <= max_y; ++py) {
    const float fy = static_cast<float>(py) + 0.5F;
    for (int px = min_x; px <= max_x; ++px) {
      const float fx = static_cast<float>(px) + 0.5F;
      const float d = std::sqrt(SegmentDistanceSquared(fx, fy, x0, y0, x1, y1));
      if (glow_radius > 0.0F && glow_color.alpha > 0U &&
          d < half_w + glow_radius) {
        const float g = 1.0F - std::clamp((d - half_w) / glow_radius, 0.0F, 1.0F);
        BlendPixelCoverage(image, px, py, glow_color, g * g);
      }
      const float cov = std::clamp(half_w + 0.55F - d, 0.0F, 1.0F);
      if (cov > 0.0F)
        BlendPixelCoverage(image, px, py, color, cov);
    }
  }
}

void DrawCornerBrackets(DebugImage &image, const float x, const float y,
                        const float width, const float height, const float leg,
                        const Color color, const Color glow_color,
                        const float stroke_w = 1.8F) noexcept {
  const float l = std::min(leg, std::min(width * 0.4F, height * 0.4F));
  const float x1 = x + width;
  const float y1 = y + height;
  DrawGlowingLine(image, x, y, x + l, y, stroke_w, color, glow_color, 2.4F);
  DrawGlowingLine(image, x, y, x, y + l, stroke_w, color, glow_color, 2.4F);
  DrawGlowingLine(image, x1, y, x1 - l, y, stroke_w, color, glow_color, 2.4F);
  DrawGlowingLine(image, x1, y, x1, y + l, stroke_w, color, glow_color, 2.4F);
  DrawGlowingLine(image, x, y1, x + l, y1, stroke_w, color, glow_color, 2.4F);
  DrawGlowingLine(image, x, y1, x, y1 - l, stroke_w, color, glow_color, 2.4F);
  DrawGlowingLine(image, x1, y1, x1 - l, y1, stroke_w, color, glow_color, 2.4F);
  DrawGlowingLine(image, x1, y1, x1, y1 - l, stroke_w, color, glow_color, 2.4F);
}

// Translucent slate-navy glass card with glowing cyan header hairline and corner brackets.
void DrawIpcaGlassPanel(DebugImage &image, const float x, const float y,
                        const float width, const float height,
                        const bool with_brackets = true) noexcept {
  FillRoundedRect(image, x + 3.0F, y + 4.0F, width, height, 6.0F,
                  WithAlpha(kShadow, 95U));
  FillRoundedRect(image, x, y, width, height, 5.0F, kPanelGlass, kPanelEdge, 1.3F);
  DrawGlowingLine(image, x + 6.0F, y + 1.5F, x + width - 6.0F, y + 1.5F, 1.5F,
                  kElectricBlue, kElectricGlow, 2.2F);
  if (with_brackets) {
    DrawCornerBrackets(image, x - 1.5F, y - 1.5F, width + 3.0F, height + 3.0F,
                       14.0F, kCyanBright, kElectricGlow, 1.6F);
  }
}

// Vector IPCA radar / tactical globe wireframe motif (clean-room geometric emblem).
void DrawTacticalGlobeRadar(DebugImage &image, const float cx, const float cy,
                            const float radius, const bool full_detail) noexcept {
  DrawFilledCircle(image, cx, cy, radius, Color{7U, 16U, 30U, 190U});
  DrawCircleRing(image, cx, cy, radius, 2.0F, kElectricBlue, kElectricGlow, 4.2F);
  DrawCircleRing(image, cx, cy, radius * 0.68F, 1.0F, WithAlpha(kElectricBlue, 130U));
  DrawCircleRing(image, cx, cy, radius * 0.35F, 0.9F, WithAlpha(kIceFaint, 140U));

  // Crosshair axes and cardinal rim ticks.
  DrawGlowingLine(image, cx - radius + 4.0F, cy, cx + radius - 4.0F, cy, 0.9F,
                  WithAlpha(kElectricBlue, 105U));
  DrawGlowingLine(image, cx, cy - radius + 4.0F, cx, cy + radius - 4.0F, 0.9F,
                  WithAlpha(kElectricBlue, 105U));
  DrawGlowingLine(image, cx, cy - radius - 5.0F, cx, cy - radius + 7.0F, 1.6F,
                  kCyanBright, kElectricGlow, 1.8F);
  DrawGlowingLine(image, cx, cy + radius - 7.0F, cx, cy + radius + 5.0F, 1.6F,
                  kCyanBright, kElectricGlow, 1.8F);
  DrawGlowingLine(image, cx - radius - 5.0F, cy, cx - radius + 7.0F, cy, 1.6F,
                  kCyanBright, kElectricGlow, 1.8F);
  DrawGlowingLine(image, cx + radius - 7.0F, cy, cx + radius + 5.0F, cy, 1.6F,
                  kCyanBright, kElectricGlow, 1.8F);

  if (full_detail) {
    // Faceted latitude arcs + longitude meridians for the IPCA global comms motif.
    constexpr int kSegments = 20;
    const std::array<float, 2> lon_scales{0.36F, 0.72F};
    for (const float scale : lon_scales) {
      for (int i = 0; i < kSegments; ++i) {
        const float a0 = (static_cast<float>(i) / kSegments) * 2.0F * kPi;
        const float a1 = (static_cast<float>(i + 1) / kSegments) * 2.0F * kPi;
        DrawGlowingLine(image, cx + std::cos(a0) * radius * scale,
                        cy + std::sin(a0) * radius * 0.96F,
                        cx + std::cos(a1) * radius * scale,
                        cy + std::sin(a1) * radius * 0.96F, 0.85F,
                        WithAlpha(kCyanBright, 78U));
      }
    }
    const std::array<float, 2> lat_offsets{-0.46F, 0.46F};
    for (const float off : lat_offsets) {
      const float y_lat = cy + radius * off;
      const float half_chord = radius * std::sqrt(std::max(0.0F, 1.0F - off * off));
      DrawGlowingLine(image, cx - half_chord + 2.0F, y_lat,
                      cx + half_chord - 2.0F, y_lat, 0.85F,
                      WithAlpha(kCyanBright, 78U));
    }

    // Radar sweep beam + warm amber operational beacons.
    DrawGlowingLine(image, cx, cy, cx + radius * 0.64F, cy - radius * 0.68F,
                    1.5F, kCyanBright, kElectricGlow, 2.8F);
    DrawFilledCircle(image, cx + radius * 0.44F, cy - radius * 0.36F, 3.6F, kAmber);
    DrawCircleRing(image, cx + radius * 0.44F, cy - radius * 0.36F, 7.5F, 1.0F,
                   WithAlpha(kAmber, 165U));
    DrawFilledCircle(image, cx - radius * 0.42F, cy + radius * 0.28F, 2.8F, kGreenOk);
    DrawFilledCircle(image, cx + radius * 0.16F, cy + radius * 0.52F, 2.6F, kCyanBright);
  } else {
    // Compact radar sweep + amber target lock pip.
    DrawGlowingLine(image, cx, cy, cx + radius * 0.62F, cy - radius * 0.62F,
                    1.3F, kCyanBright, kElectricGlow, 2.2F);
    DrawFilledCircle(image, cx + radius * 0.36F, cy - radius * 0.28F, 3.0F, kAmber);
    DrawFilledCircle(image, cx, cy, 2.2F, kCyanBright);
  }
}

struct TextStyle {
  float height = 16.0F;
  float stroke_radius = 0.75F;
  float tracking = 0.1F;
  Color color = kInk;
  bool shadow = false;
};

[[nodiscard]] float GlyphWidth(const TextStyle &style) noexcept {
  return style.height * 0.56F;
}

[[nodiscard]] float MeasureText(const std::string_view text,
                                const TextStyle &style) noexcept {
  float width = 0.0F;
  const float glyph_width = GlyphWidth(style);
  for (const char character : text) {
    const Glyph glyph = FindGlyph(character);
    width += glyph_width * glyph.advance + style.height * style.tracking;
  }
  if (!text.empty())
    width -= style.height * style.tracking;
  return width;
}

void DrawText(DebugImage &image, const std::string_view text, const float x,
              const float y, const TextStyle &style) noexcept {
  if (style.shadow) {
    float shadow_cursor = x + 1.5F;
    const float glyph_width = GlyphWidth(style);
    for (const char character : text) {
      const Glyph glyph = FindGlyph(character);
      for (const Stroke &stroke : glyph.strokes) {
        DrawAntialiasedStroke(
            image, shadow_cursor + stroke.x0 * glyph_width,
            y + 1.5F + stroke.y0 * style.height,
            shadow_cursor + stroke.x1 * glyph_width,
            y + 1.5F + stroke.y1 * style.height,
            style.stroke_radius + 0.15F, kShadow);
      }
      shadow_cursor +=
          glyph_width * glyph.advance + style.height * style.tracking;
    }
  }
  float cursor = x;
  const float glyph_width = GlyphWidth(style);
  for (const char character : text) {
    const Glyph glyph = FindGlyph(character);
    for (const Stroke &stroke : glyph.strokes) {
      DrawAntialiasedStroke(
          image, cursor + stroke.x0 * glyph_width, y + stroke.y0 * style.height,
          cursor + stroke.x1 * glyph_width, y + stroke.y1 * style.height,
          style.stroke_radius, style.color);
    }
    cursor += glyph_width * glyph.advance + style.height * style.tracking;
  }
}

void DrawCenteredText(DebugImage &image, const std::string_view text,
                      const float center_x, const float y,
                      const TextStyle &style) noexcept {
  DrawText(image, text, center_x - MeasureText(text, style) * 0.5F, y, style);
}

void DrawCenteredFittedText(DebugImage &image, const std::string_view text,
                            const float center_x, const float y,
                            const float max_width, const TextStyle &base,
                            const float min_height = 7.5F) noexcept {
  if (text.empty() || max_width <= 0.0F || base.height <= 0.0F)
    return;
  TextStyle fitted = base;
  float eff_y = y;
  const float measured = MeasureText(text, base);
  if (measured > max_width && measured > 1.0e-3F) {
    const float eff_h = std::max(min_height, base.height * (max_width / measured));
    fitted.stroke_radius =
        std::max(0.48F, base.stroke_radius * (eff_h / base.height));
    fitted.height = eff_h;
    eff_y = y + (base.height - eff_h) * 0.5F;
  }
  std::string_view clipped = text;
  while (!clipped.empty() && MeasureText(clipped, fitted) > max_width)
    clipped.remove_suffix(1U);
  if (!clipped.empty())
    DrawCenteredText(image, clipped, center_x, eff_y, fitted);
}

void DrawLeftFittedText(DebugImage &image, const std::string_view text,
                        const float x, const float y, const float max_width,
                        const TextStyle &base,
                        const float min_height = 7.0F) noexcept {
  if (text.empty() || max_width <= 0.0F || base.height <= 0.0F)
    return;
  TextStyle fitted = base;
  float eff_y = y;
  const float measured = MeasureText(text, base);
  if (measured > max_width && measured > 1.0e-3F) {
    const float eff_h = std::max(min_height, base.height * (max_width / measured));
    fitted.stroke_radius =
        std::max(0.46F, base.stroke_radius * (eff_h / base.height));
    fitted.height = eff_h;
    eff_y = y + (base.height - eff_h) * 0.5F;
  }
  std::string_view clipped = text;
  while (!clipped.empty() && MeasureText(clipped, fitted) > max_width)
    clipped.remove_suffix(1U);
  if (!clipped.empty())
    DrawText(image, clipped, x, eff_y, fitted);
}

void DrawChrome(DebugImage &image, const std::string_view section,
                const std::string_view index) noexcept {
  // Outer IPCA frame corner brackets.
  DrawCornerBrackets(image, 36.0F, 30.0F, 888.0F, 480.0F, 28.0F,
                     kCyanBright, kElectricGlow, 1.8F);

  // Glowing IPCA header banner bar (48..912, y=38..98).
  for (int py = 38; py < 98; ++py) {
    const float v = static_cast<float>(py - 38) / 60.0F;
    const Color band = LerpColor(Color{16U, 42U, 78U, 224U},
                                 Color{9U, 20U, 38U, 210U}, v);
    FillRect(image, 48, py, 864, 1, band);
  }
  DrawGlowingLine(image, 48.0F, 39.0F, 912.0F, 39.0F, 1.5F, kElectricBlue,
                  kElectricGlow, 2.2F);
  DrawGlowingLine(image, 48.0F, 97.5F, 912.0F, 97.5F, 1.6F, kElectricBlue,
                  kElectricGlow, 2.4F);
  DrawGlowingLine(image, 62.0F, 48.0F, 62.0F, 88.0F, 3.2F, kCyanBright,
                  kElectricGlow, 2.4F);

  DrawText(image, "IPCA // SECURE OPERATIONS TERMINAL", 76.0F, 50.0F,
           TextStyle{.height = 11.5F,
                     .stroke_radius = 0.62F,
                     .tracking = 0.16F,
                     .color = kCyanBright});
  DrawText(image, section, 76.0F, 72.0F,
           TextStyle{.height = 13.0F,
                     .stroke_radius = 0.72F,
                     .tracking = 0.14F,
                     .color = kInk,
                     .shadow = true});

  // Right-side glowing screen index badge pill.
  FillRoundedRect(image, 796.0F, 52.0F, 100.0F, 32.0F, 4.0F, kPanelInset,
                  kElectricBlue, 1.2F);
  DrawCenteredText(image, index, 846.0F, 61.5F,
                   TextStyle{.height = 12.5F,
                             .stroke_radius = 0.72F,
                             .tracking = 0.14F,
                             .color = kAmber});

  // Bottom footer separator rule.
  DrawGlowingLine(image, 48.0F, 474.0F, 912.0F, 474.0F, 1.2F,
                  WithAlpha(kElectricBlue, 190U), kElectricGlow, 1.6F);
}

void DrawMenuRow(DebugImage &image, const std::string_view label, const int x,
                 const int y, const int width, const bool selected,
                 const bool hovered = false) noexcept {
  constexpr int kRowH = 42;
  const float fx = static_cast<float>(x);
  const float fy = static_cast<float>(y);
  const float fw = static_cast<float>(width);
  const float fh = static_cast<float>(kRowH);

  if (selected) {
    FillRoundedRect(image, fx, fy, fw, fh, 3.5F, kRowSelected,
                    WithAlpha(kElectricBlue, 215U), 1.2F);
    // Subtle midline electric-blue glow flare across selected row.
    FillRect(image, x + 6, y + kRowH / 2, width - 12, 1,
             WithAlpha(kElectricBlue, 60U));
    // Warm amber vertical active bar + glowing cyan '[' ']' selection brackets.
    FillRect(image, x + 2, y + 4, 4, kRowH - 8, kAmber);
    DrawCornerBrackets(image, fx + 1.0F, fy + 1.0F, fw - 2.0F, fh - 2.0F, 11.0F,
                       kCyanBright, kElectricGlow, 1.7F);
    FillRect(image, x + 12, y + kRowH - 2, width - 24, 1, kAmberDim);
  } else if (hovered) {
    FillRoundedRect(image, fx, fy, fw, fh, 3.5F, Color{18U, 50U, 86U, 232U},
                    kCyanBright, 1.4F);
    FillRect(image, x + 2, y + 6, 3, kRowH - 12, kCyanBright);
  } else {
    FillRoundedRect(image, fx, fy, fw, fh, 3.5F, kRowBg,
                    WithAlpha(kPanelEdge, 155U), 1.0F);
    FillRect(image, x + 2, y + 7, 2, kRowH - 14, WithAlpha(kElectricBlue, 150U));
  }

  DrawText(image, label, static_cast<float>(x + 22), static_cast<float>(y + 11),
           TextStyle{.height = 19.0F,
                     .stroke_radius = 0.92F,
                     .tracking = 0.12F,
                     .color = selected ? kAmber : kInk,
                     .shadow = true});
}

void DrawHelp(DebugImage &image, const std::string_view help) noexcept {
  DrawCenteredText(image, help, 480.0F, 488.0F,
                   TextStyle{.height = 11.5F,
                             .stroke_radius = 0.62F,
                             .tracking = 0.13F,
                             .color = kIceDim});
}

void DrawTitleScreen(DebugImage &image,
                     const TacticalMenuImageModel &model) noexcept {
  DrawChrome(image, "SECURE ACCESS", "01 / 04");

  // Left hero title block.
  DrawText(image, "SYPHON FILTER", 76.0F, 126.0F,
           TextStyle{.height = 34.0F,
                     .stroke_radius = 1.4F,
                     .tracking = 0.13F,
                     .color = kInk,
                     .shadow = true});
  DrawText(image, "THE OMEGA STRAIN", 78.0F, 174.0F,
           TextStyle{.height = 13.5F,
                     .stroke_radius = 0.72F,
                     .tracking = 0.2F,
                     .color = kCyanBright});
  DrawGlowingLine(image, 76.0F, 198.0F, 444.0F, 198.0F, 1.3F, kElectricBlue,
                  kElectricGlow, 2.0F);

  // Decorative IPCA tactical globe/radar emblem (clean-room geometric motif).
  DrawTacticalGlobeRadar(image, 260.0F, 308.0F, 88.0F, true);

  // Bottom-left encrypted uplink status strip.
  FillRoundedRect(image, 76.0F, 412.0F, 368.0F, 36.0F, 4.0F, kPanelGlass,
                  kPanelEdge, 1.1F);
  FillRect(image, 76, 417, 3, 26, kGreenOk);
  DrawFilledCircle(image, 96.0F, 430.0F, 4.0F, kAmber);
  DrawText(image, "LINK STATUS: READY // ENCRYPTED", 110.0F, 424.0F,
           TextStyle{.height = 11.0F,
                     .stroke_radius = 0.62F,
                     .tracking = 0.13F,
                     .color = kIceDim});

  // Right-column IPCA glass command deck.
  DrawIpcaGlassPanel(image, 508.0F, 128.0F, 376.0F, 320.0F, true);
  DrawText(image, "OPERATIVE ACCESS", 534.0F, 148.0F,
           TextStyle{.height = 11.5F,
                     .stroke_radius = 0.64F,
                     .tracking = 0.17F,
                     .color = kCyanBright});
  DrawGlowingLine(image, 534.0F, 170.0F, 858.0F, 170.0F, 1.0F,
                  WithAlpha(kPanelEdge, 185U));

  constexpr std::array<std::string_view, 3> rows{"CREATE AGENT", "LOAD AGENT",
                                                 "QUIT"};
  for (std::size_t index = 0U; index < rows.size(); ++index) {
    DrawMenuRow(image, rows[index], 534, 190 + static_cast<int>(index) * 62,
                324, model.selected_row == index);
  }
  DrawText(image, "IPCA CLEARANCE LEVEL 4", 534.0F, 414.0F,
           TextStyle{.height = 10.0F,
                     .stroke_radius = 0.56F,
                     .tracking = 0.15F,
                     .color = kIceDim});

  DrawHelp(image, "ARROWS / W S  NAVIGATE     ENTER / CLICK  SELECT");
}

void DrawCreateAgentScreen(DebugImage &image,
                           const TacticalMenuImageModel &model) noexcept {
  DrawChrome(image, "FIELD OPERATIVE REGISTRATION", "02 / 04");
  DrawText(image, "CREATE AGENT", 76.0F, 122.0F,
           TextStyle{.height = 30.0F,
                     .stroke_radius = 1.3F,
                     .tracking = 0.14F,
                     .color = kInk,
                     .shadow = true});
  DrawText(image, "NEW FIELD OPERATIVE DOSSIER", 78.0F, 162.0F,
           TextStyle{.height = 11.5F,
                     .stroke_radius = 0.62F,
                     .tracking = 0.16F,
                     .color = kCyanBright});
  DrawTacticalGlobeRadar(image, 842.0F, 146.0F, 32.0F, false);

  if (model.create_agent_presentation ==
      CreateAgentPresentation::Confirmation) {
    DrawIpcaGlassPanel(image, 174.0F, 196.0F, 612.0F, 224.0F, true);
    DrawCenteredText(image, "CONFIRM OPERATIVE REGISTRATION", 480.0F, 218.0F,
                     TextStyle{.height = 13.0F,
                               .stroke_radius = 0.72F,
                               .tracking = 0.16F,
                               .color = kCyanBright});

    FillRoundedRect(image, 232.0F, 250.0F, 496.0F, 58.0F, 4.0F, kPanelInset,
                    WithAlpha(kAmber, 210U), 1.3F);
    DrawCenteredText(image, model.agent_name, 480.0F, 267.0F,
                     TextStyle{.height = 23.0F,
                               .stroke_radius = 1.05F,
                               .tracking = 0.14F,
                               .color = kAmber,
                               .shadow = true});

    DrawMenuRow(image, "CREATE AGENT", 232, 340, 234, model.selected_row == 0U);
    DrawMenuRow(image, "RETURN", 494, 340, 234, model.selected_row == 1U);
    DrawHelp(image, "ENTER / CLICK  CONFIRM     ESC  RETURN");
    return;
  }

  DrawIpcaGlassPanel(image, 76.0F, 196.0F, 808.0F, 134.0F, true);
  DrawText(image, "OPERATIVE CALLSIGN", 104.0F, 216.0F,
           TextStyle{.height = 11.5F,
                     .stroke_radius = 0.62F,
                     .tracking = 0.17F,
                     .color = kCyanBright});
  const bool empty =
      model.create_agent_presentation == CreateAgentPresentation::Empty;

  // Status pill on top-right of callsign card.
  FillRoundedRect(image, 672.0F, 210.0F, 184.0F, 24.0F, 3.0F, kPanelInset,
                  empty ? kAmberDim : kGreenOk, 1.1F);
  DrawCenteredText(image, empty ? "AWAITING INPUT" : "CALLSIGN READY", 764.0F,
                   217.0F,
                   TextStyle{.height = 10.0F,
                             .stroke_radius = 0.62F,
                             .tracking = 0.14F,
                             .color = empty ? kAmber : kGreenOk});

  // Recessed callsign input field.
  FillRoundedRect(image, 104.0F, 246.0F, 752.0F, 58.0F, 4.0F, kPanelInset,
                  empty ? kElectricBlue : kAmberDim, 1.2F);
  DrawText(image, empty ? "ENTER AGENT NAME" : model.agent_name, 128.0F, 264.0F,
           TextStyle{.height = 22.0F,
                     .stroke_radius = 0.98F,
                     .tracking = 0.13F,
                     .color = empty ? kIceDim : kInk,
                     .shadow = !empty});
  if (empty) {
    FillRect(image, 118, 261, 3, 28, kAmber);
    DrawHelp(image, "TYPE TO NAME AGENT     ENTER  CONTINUE     ESC  RETURN");
    return;
  }

  DrawMenuRow(image, "CONTINUE", 232, 364, 232, model.selected_row == 0U);
  DrawMenuRow(image, "BACK", 496, 364, 232, model.selected_row == 1U);
  DrawHelp(image, "ARROWS / W S  NAVIGATE     ENTER / CLICK  SELECT");
}

void DrawLoadAgentScreen(DebugImage &image,
                         const TacticalMenuImageModel &model) noexcept {
  DrawChrome(image, "PERSONNEL ARCHIVE", "03 / 04");
  DrawText(image, "LOAD AGENT", 76.0F, 122.0F,
           TextStyle{.height = 30.0F,
                     .stroke_radius = 1.3F,
                     .tracking = 0.14F,
                     .color = kInk,
                     .shadow = true});
  DrawText(image, "LOCAL OPERATIVE RECORDS", 78.0F, 162.0F,
           TextStyle{.height = 11.5F,
                     .stroke_radius = 0.62F,
                     .tracking = 0.17F,
                     .color = kCyanBright});
  DrawTacticalGlobeRadar(image, 842.0F, 146.0F, 32.0F, false);

  DrawIpcaGlassPanel(image, 76.0F, 190.0F, 808.0F, 262.0F, true);

  if (model.saved_agent_count == 0U) {
    FillRoundedRect(image, 134.0F, 224.0F, 692.0F, 124.0F, 4.0F, kPanelInset,
                    WithAlpha(kPanelEdge, 185U), 1.1F);
    DrawCenteredText(image, "NO AGENTS ON FILE", 480.0F, 260.0F,
                     TextStyle{.height = 19.0F,
                               .stroke_radius = 0.88F,
                               .tracking = 0.15F,
                               .color = kInk,
                               .shadow = true});
    DrawCenteredText(image, "REGISTER A NEW OPERATIVE FROM THE TITLE TERMINAL",
                     480.0F, 298.0F,
                     TextStyle{.height = 10.5F,
                               .stroke_radius = 0.58F,
                               .tracking = 0.13F,
                               .color = kIceDim});
  } else {
    for (std::size_t index = 0U; index < model.saved_agent_count; ++index) {
      const int y = 208 + static_cast<int>(index) * 58;
      const bool selected = model.selected_row == index;
      FillRoundedRect(image, 102.0F, static_cast<float>(y), 44.0F, 42.0F, 3.5F,
                      selected ? kRowSelected : kPanelInset,
                      selected ? kAmber : kPanelEdge, 1.1F);
      DrawCenteredText(
          image, index == 0U ? "01" : (index == 1U ? "02" : "03"), 124.0F,
          static_cast<float>(y + 14),
          TextStyle{.height = 14.0F,
                    .stroke_radius = 0.72F,
                    .tracking = 0.12F,
                    .color = selected ? kAmber : kCyanBright});
      DrawMenuRow(image, model.saved_agent_labels[index], 158, y, 696,
                  selected);
    }
  }

  DrawMenuRow(image, "BACK", 646, 392, 208,
              model.selected_row == model.saved_agent_count);
  DrawHelp(image, "ARROWS / W S  NAVIGATE     ENTER / CLICK  LOAD");
}

void DrawBriefingTabHoverSegment(DebugImage &image,
                                 const TacticalBriefingHover hover,
                                 const bool hc) noexcept {
  if (hover < TacticalBriefingHover::Tab0 ||
      hover > TacticalBriefingHover::Tab3) {
    return;
  }
  const int idx = static_cast<int>(hover) -
                  static_cast<int>(TacticalBriefingHover::Tab0);
  const float qx = 524.0F + static_cast<float>(idx) * 90.0F;
  FillRoundedRect(image, qx + 2.0F, 152.0F, 86.0F, 22.0F, 3.0F,
                  hc ? Color{44U, 44U, 0U, 235U} : Color{22U, 68U, 114U, 175U},
                  hc ? Color{255U, 255U, 0U, 255U} : kCyanBright, 1.2F);
}

void DrawBriefingSectorHoverPill(DebugImage &image,
                                 const TacticalBriefingHover hover,
                                 const bool hc) noexcept {
  if (hover != TacticalBriefingHover::PrevSector &&
      hover != TacticalBriefingHover::NextSector) {
    return;
  }
  const bool is_prev = hover == TacticalBriefingHover::PrevSector;
  const float px = is_prev ? 82.0F : 670.0F;
  const Color bg = hc ? Color{36U, 36U, 0U, 255U} : Color{18U, 56U, 96U, 235U};
  const Color fg = hc ? Color{255U, 255U, 0U, 255U} : kCyanBright;
  FillRoundedRect(image, px, 250.0F, 28.0F, 36.0F, 3.5F, bg, fg, 1.4F);
  DrawCenteredText(image, is_prev ? "<" : ">", px + 14.0F, 260.0F,
                   TextStyle{.height = 16.0F,
                             .stroke_radius = 0.85F,
                             .tracking = 0.08F,
                             .color = fg,
                             .shadow = !hc});
}

void DrawBriefingScreen(DebugImage &image,
                        const TacticalMenuImageModel &model) noexcept {
  const bool has_sub_view =
      !model.sub_view_heading.empty() || model.sub_view_line_count > 0U;
  const bool hc = model.high_contrast;
  const TacticalBriefingHover hover = model.briefing_hover;

  if (!hc && !has_sub_view) {
    DrawChrome(image, "OPERATIONS ROOM", "04 / 04");
    DrawText(image, "MISSION BRIEFING", 76.0F, 122.0F,
             TextStyle{.height = 30.0F,
                       .stroke_radius = 1.3F,
                       .tracking = 0.14F,
                       .color = kInk,
                       .shadow = true});
    DrawText(image, "DEPLOYMENT TERMINAL // INTEL ACTIVE", 78.0F, 162.0F,
             TextStyle{.height = 11.5F,
                       .stroke_radius = 0.62F,
                       .tracking = 0.16F,
                       .color = kCyanBright});

    DrawIpcaGlassPanel(image, 76.0F, 194.0F, 808.0F, 154.0F, true);
    FillRect(image, 78, 206, 4, 130, kCyanBright);

    DrawText(image, "CURRENT ASSIGNMENT", 106.0F, 214.0F,
             TextStyle{.height = 11.5F,
                       .stroke_radius = 0.62F,
                       .tracking = 0.17F,
                       .color = kCyanBright});
    const bool has_mission = !model.mission_label.empty();
    FillRoundedRect(image, 106.0F, 240.0F, 598.0F, 56.0F, 4.0F, kPanelInset,
                    has_mission ? kElectricBlue : kPanelEdge, 1.1F);
    DrawText(image, has_mission ? model.mission_label : "NO MISSION SELECTED",
             126.0F, 257.0F,
             TextStyle{.height = 22.0F,
                       .stroke_radius = 0.96F,
                       .tracking = 0.13F,
                       .color = has_mission ? kInk : kIceDim,
                       .shadow = has_mission});
    DrawBriefingSectorHoverPill(image, hover, false);
    DrawText(image,
             has_mission ? "STATUS: BRIEFING READY // COMMS ENCRYPTED"
                         : "STATUS: AWAITING SECTOR SELECTION",
             106.0F, 314.0F,
             TextStyle{.height = 10.5F,
                       .stroke_radius = 0.6F,
                       .tracking = 0.14F,
                       .color = has_mission ? kGreenOk : kAmber});

    // Right-side tactical target radar reticle inside briefing card.
    DrawTacticalGlobeRadar(image, 792.0F, 271.0F, 52.0F, false);

    DrawMenuRow(image, "ENTER BRIEFING", 214, 382, 268, model.selected_row == 0U,
                hover == TacticalBriefingHover::Deploy);
    DrawMenuRow(image, "RETURN", 506, 382, 232, model.selected_row == 1U,
                hover == TacticalBriefingHover::Return);
    DrawHelp(image, "ENTER / CLICK  SELECT     ESC  RETURN");

    constexpr Color kTelemetryBg{6U, 13U, 24U, 242U};
    if (!model.agency_rank_label.empty()) {
      const bool rank_hov = hover == TacticalBriefingHover::ToggleRanks;
      FillRoundedRect(image, 524.0F, 116.0F, 360.0F, 28.0F, 4.0F,
                      rank_hov ? Color{26U, 54U, 88U, 246U} : kTelemetryBg,
                      rank_hov ? kAmber : WithAlpha(kAmber, 225U),
                      rank_hov ? 1.7F : 1.2F);
      DrawCenteredFittedText(image, model.agency_rank_label, 704.0F, 124.0F,
                             336.0F,
                             TextStyle{.height = 12.0F,
                                       .stroke_radius = 0.68F,
                                       .tracking = 0.14F,
                                       .color = kAmber,
                                       .shadow = true});
    }
    if (!model.sub_view_tab_hint.empty()) {
      FillRoundedRect(image, 524.0F, 150.0F, 360.0F, 26.0F, 4.0F, kTelemetryBg,
                      WithAlpha(kCyanBright, 220U), 1.1F);
      DrawBriefingTabHoverSegment(image, hover, false);
      DrawCenteredFittedText(image, model.sub_view_tab_hint, 704.0F, 157.5F,
                             336.0F,
                             TextStyle{.height = 11.0F,
                                       .stroke_radius = 0.62F,
                                       .tracking = 0.13F,
                                       .color = kCyanBright,
                                       .shadow = true});
    }
    if (!model.campaign_stats_line.empty()) {
      FillRoundedRect(image, 332.0F, 208.0F, 372.0F, 24.0F, 3.5F, kTelemetryBg,
                      WithAlpha(kElectricBlue, 215U), 1.1F);
      DrawCenteredFittedText(image, model.campaign_stats_line, 518.0F, 215.0F,
                             352.0F,
                             TextStyle{.height = 10.5F,
                                       .stroke_radius = 0.60F,
                                       .tracking = 0.12F,
                                       .color = kInk,
                                       .shadow = true});
    }
    if (!model.agency_medals_line.empty()) {
      FillRoundedRect(image, 76.0F, 432.0F, 808.0F, 34.0F, 4.0F, kTelemetryBg,
                      WithAlpha(kAmber, 220U), 1.2F);
      FillRect(image, 78, 437, 3, 24, kAmber);
      DrawCenteredFittedText(image, model.agency_medals_line, 482.0F, 443.0F,
                             772.0F,
                             TextStyle{.height = 11.5F,
                                       .stroke_radius = 0.64F,
                                       .tracking = 0.10F,
                                       .color = kAmber,
                                       .shadow = true});
    }
    return;
  }

  // Palette unified across CustomIpca and WCAG AAA high_contrast modes.
  const Color c_ink = hc ? Color{255U, 255U, 255U, 255U} : kInk;
  const Color c_accent = hc ? Color{255U, 255U, 0U, 255U} : kCyanBright;
  const Color c_blue = hc ? Color{255U, 255U, 0U, 255U} : kElectricBlue;
  const Color c_glow = hc ? Color{255U, 255U, 0U, 110U} : kElectricGlow;
  const Color c_gold = hc ? Color{255U, 255U, 0U, 255U} : kAmber;
  const Color c_muted = hc ? Color{224U, 224U, 224U, 255U} : kIceDim;
  const Color c_ok = hc ? Color{0U, 255U, 128U, 255U} : kGreenOk;
  const Color c_panel = hc ? Color{0U, 0U, 0U, 255U} : kPanelGlass;
  const Color c_inset = hc ? Color{12U, 12U, 12U, 255U} : kPanelInset;
  const Color c_row_alt = hc ? Color{18U, 18U, 18U, 255U} : Color{14U, 30U, 52U, 175U};
  const Color c_edge = hc ? Color{255U, 255U, 0U, 255U} : kPanelEdge;
  const Color c_telem_bg = hc ? Color{0U, 0U, 0U, 255U} : Color{6U, 13U, 24U, 242U};

  if (hc) {
    DrawCornerBrackets(image, 36.0F, 30.0F, 888.0F, 480.0F, 28.0F,
                       c_accent, c_glow, 1.8F);
    FillRect(image, 48, 38, 864, 60, Color{0U, 0U, 0U, 255U});
    DrawGlowingLine(image, 48.0F, 39.0F, 912.0F, 39.0F, 1.6F, c_blue, c_glow, 1.8F);
    DrawGlowingLine(image, 48.0F, 97.5F, 912.0F, 97.5F, 1.6F, c_blue, c_glow, 1.8F);
    DrawGlowingLine(image, 62.0F, 48.0F, 62.0F, 88.0F, 3.2F, c_accent, c_glow, 1.8F);
    DrawText(image, "IPCA // SECURE OPERATIONS TERMINAL", 76.0F, 50.0F,
             TextStyle{.height = 11.5F,
                       .stroke_radius = 0.64F,
                       .tracking = 0.16F,
                       .color = c_accent});
    DrawText(image, "OPERATIONS ROOM", 76.0F, 72.0F,
             TextStyle{.height = 13.0F,
                       .stroke_radius = 0.72F,
                       .tracking = 0.14F,
                       .color = c_ink});
    FillRoundedRect(image, 796.0F, 52.0F, 100.0F, 32.0F, 4.0F, c_inset, c_edge, 1.4F);
    DrawCenteredText(image, "04 / 04", 846.0F, 61.5F,
                     TextStyle{.height = 12.5F,
                               .stroke_radius = 0.72F,
                               .tracking = 0.14F,
                               .color = c_gold});
    DrawGlowingLine(image, 48.0F, 474.0F, 912.0F, 474.0F, 1.4F, c_blue, c_glow, 1.4F);
  } else {
    DrawChrome(image, "OPERATIONS ROOM", "04 / 04");
  }

  DrawText(image, "MISSION BRIEFING", 76.0F, 122.0F,
           TextStyle{.height = 30.0F,
                     .stroke_radius = 1.3F,
                     .tracking = 0.14F,
                     .color = c_ink,
                     .shadow = !hc});
  DrawText(image, "DEPLOYMENT TERMINAL // INTEL ACTIVE", 78.0F, 162.0F,
           TextStyle{.height = 11.5F,
                     .stroke_radius = 0.62F,
                     .tracking = 0.16F,
                     .color = c_accent});

  // Top-right Rank + Sub-View Tab Hint pills (y=116..176, strictly above y=186 card).
  if (!model.agency_rank_label.empty()) {
    const bool rank_hov = hover == TacticalBriefingHover::ToggleRanks;
    FillRoundedRect(image, 524.0F, 116.0F, 360.0F, 28.0F, 4.0F,
                    rank_hov ? (hc ? Color{44U, 44U, 0U, 255U}
                                   : Color{26U, 54U, 88U, 246U})
                             : c_telem_bg,
                    rank_hov ? (hc ? c_gold : kAmber)
                             : (hc ? c_gold : WithAlpha(kAmber, 225U)),
                    rank_hov ? 1.8F : (hc ? 1.4F : 1.2F));
    DrawCenteredFittedText(image, model.agency_rank_label, 704.0F, 124.0F,
                           336.0F,
                           TextStyle{.height = 12.0F,
                                     .stroke_radius = 0.68F,
                                     .tracking = 0.14F,
                                     .color = c_gold,
                                     .shadow = !hc});
  }
  if (!model.sub_view_tab_hint.empty()) {
    FillRoundedRect(image, 524.0F, 150.0F, 360.0F, 26.0F, 4.0F, c_telem_bg,
                    hc ? c_accent : WithAlpha(kCyanBright, 220U), hc ? 1.4F : 1.1F);
    DrawBriefingTabHoverSegment(image, hover, hc);
    DrawCenteredFittedText(image, model.sub_view_tab_hint, 704.0F, 157.5F,
                           336.0F,
                           TextStyle{.height = 11.0F,
                                     .stroke_radius = 0.62F,
                                     .tracking = 0.13F,
                                     .color = c_accent,
                                     .shadow = !hc});
  }

  if (has_sub_view) {
    // Structured IPCA sub-view card (x=76..884, y=186..422) for BRIEFING, MEDALS, RANKS, DOSSIER.
    if (hc) {
      FillRoundedRect(image, 76.0F, 186.0F, 808.0F, 236.0F, 5.0F, c_panel, c_edge, 1.5F);
      DrawCornerBrackets(image, 74.5F, 184.5F, 811.0F, 239.0F, 14.0F,
                         c_accent, c_glow, 1.6F);
    } else {
      DrawIpcaGlassPanel(image, 76.0F, 186.0F, 808.0F, 236.0F, true);
    }
    FillRect(image, 78, 196, 4, 216, c_accent);

    const std::string_view heading = model.sub_view_heading.empty()
        ? std::string_view{"COMMAND CENTER INTEL"}
        : model.sub_view_heading;
    const std::string_view subheading = !model.sub_view_subheading.empty()
        ? model.sub_view_subheading
        : model.campaign_stats_line;

    DrawLeftFittedText(image, heading, 98.0F, 197.0F,
                       subheading.empty() ? 764.0F : 430.0F,
                       TextStyle{.height = 15.0F,
                                 .stroke_radius = 0.78F,
                                 .tracking = 0.13F,
                                 .color = c_gold,
                                 .shadow = !hc},
                       8.5F);
    if (!subheading.empty()) {
      FillRoundedRect(image, 540.0F, 194.0F, 328.0F, 22.0F, 3.5F, c_inset,
                      hc ? c_edge : WithAlpha(kElectricBlue, 200U), 1.1F);
      DrawCenteredFittedText(image, subheading, 704.0F, 200.0F, 312.0F,
                             TextStyle{.height = 10.5F,
                                       .stroke_radius = 0.60F,
                                       .tracking = 0.11F,
                                       .color = c_accent,
                                       .shadow = !hc},
                             7.0F);
    }
    DrawGlowingLine(image, 96.0F, 222.0F, 868.0F, 222.0F, 1.1F,
                    hc ? c_edge : WithAlpha(kElectricBlue, 185U));

    const std::size_t line_n =
        std::min(model.sub_view_line_count, model.sub_view_lines.size());
    const float stride = line_n <= 7U ? 25.0F : 18.6F;
    const float text_h = line_n <= 7U ? 11.5F : 10.0F;
    const float row_h = stride - 2.5F;
    for (std::size_t i = 0U; i < line_n; ++i) {
      const float ry = 229.0F + static_cast<float>(i) * stride;
      const std::string_view line = model.sub_view_lines[i];
      const bool highlight_row =
          (!line.empty() && line.front() == '>') ||
          line.find("[CURRENT]") != std::string_view::npos ||
          line.find("[ACTIVE]") != std::string_view::npos;
      const bool earned_row =
          line.find("[EARNED]") != std::string_view::npos ||
          line.find("CLEARED") != std::string_view::npos;
      const bool locked_row =
          line.find("[LOCKED]") != std::string_view::npos;
      if (highlight_row) {
        FillRoundedRect(image, 96.0F, ry, 772.0F, row_h, 3.0F,
                        hc ? Color{36U, 36U, 0U, 255U} : kRowSelected,
                        c_gold, 1.1F);
      } else if ((i % 2U) == 0U) {
        FillRoundedRect(image, 96.0F, ry, 772.0F, row_h, 2.5F, c_row_alt);
      }
      const Color pip_col = highlight_row
          ? c_gold
          : (earned_row ? c_ok : (locked_row ? c_muted : c_accent));
      DrawFilledCircle(image, 105.0F, ry + row_h * 0.5F, 2.4F, pip_col);
      const Color line_col = highlight_row
          ? c_gold
          : (earned_row ? c_ok : (locked_row ? c_muted : c_ink));
      DrawLeftFittedText(image, line, 116.0F, ry + (row_h - text_h) * 0.5F,
                         744.0F,
                         TextStyle{.height = text_h,
                                   .stroke_radius = line_n <= 7U ? 0.64F : 0.58F,
                                   .tracking = 0.11F,
                                   .color = line_col,
                                   .shadow = !hc},
                         7.0F);
    }

    if (!model.agency_medals_line.empty()) {
      FillRoundedRect(image, 76.0F, 432.0F, 808.0F, 34.0F, 4.0F, c_telem_bg,
                      hc ? c_gold : WithAlpha(kAmber, 220U), hc ? 1.4F : 1.2F);
      FillRect(image, 78, 437, 3, 24, c_gold);
      DrawCenteredFittedText(image, model.agency_medals_line, 482.0F, 443.0F,
                             772.0F,
                             TextStyle{.height = 11.5F,
                                       .stroke_radius = 0.64F,
                                       .tracking = 0.10F,
                                       .color = c_gold,
                                       .shadow = !hc});
    }
    DrawCenteredText(image, "A / D OR TAB  SWITCH VIEW     R  RANKS     ESC  RETURN",
                     480.0F, 488.0F,
                     TextStyle{.height = 11.5F,
                               .stroke_radius = 0.62F,
                               .tracking = 0.13F,
                               .color = hc ? c_ink : kIceDim});
    return;
  }

  // High-contrast Hub presentation (hc == true && !has_sub_view).
  FillRoundedRect(image, 76.0F, 194.0F, 808.0F, 154.0F, 5.0F, c_panel, c_edge, 1.5F);
  DrawCornerBrackets(image, 74.5F, 192.5F, 811.0F, 157.0F, 14.0F,
                     c_accent, c_glow, 1.6F);
  FillRect(image, 78, 206, 4, 130, c_accent);

  DrawText(image, "CURRENT ASSIGNMENT", 106.0F, 214.0F,
           TextStyle{.height = 11.5F,
                     .stroke_radius = 0.62F,
                     .tracking = 0.17F,
                     .color = c_accent});
  const bool has_mission = !model.mission_label.empty();
  FillRoundedRect(image, 106.0F, 240.0F, 598.0F, 56.0F, 4.0F, c_inset,
                  c_edge, 1.4F);
  DrawText(image, has_mission ? model.mission_label : "NO MISSION SELECTED",
           126.0F, 257.0F,
           TextStyle{.height = 22.0F,
                     .stroke_radius = 0.96F,
                     .tracking = 0.13F,
                     .color = has_mission ? c_ink : c_muted});
  DrawBriefingSectorHoverPill(image, hover, true);
  DrawText(image,
           has_mission ? "STATUS: BRIEFING READY // COMMS ENCRYPTED"
                       : "STATUS: AWAITING SECTOR SELECTION",
           106.0F, 314.0F,
           TextStyle{.height = 10.5F,
                     .stroke_radius = 0.6F,
                     .tracking = 0.14F,
                     .color = has_mission ? c_ok : c_gold});

  DrawCircleRing(image, 792.0F, 271.0F, 52.0F, 2.0F, c_accent, c_glow, 2.4F);
  DrawCircleRing(image, 792.0F, 271.0F, 34.0F, 1.1F, c_ink);
  DrawFilledCircle(image, 792.0F, 271.0F, 3.0F, c_gold);

  const auto draw_hc_btn = [&](const std::string_view label, const int bx,
                               const int by, const int bw, const bool sel,
                               const bool hov) {
    FillRoundedRect(image, static_cast<float>(bx), static_cast<float>(by),
                    static_cast<float>(bw), 42.0F, 3.5F,
                    sel ? Color{36U, 36U, 0U, 255U}
                        : (hov ? Color{28U, 28U, 0U, 255U} : c_inset),
                    c_edge, sel ? 1.8F : (hov ? 1.6F : 1.2F));
    if (sel)
      FillRect(image, bx + 2, by + 4, 4, 34, c_gold);
    else if (hov)
      FillRect(image, bx + 2, by + 6, 3, 30, c_gold);
    DrawText(image, label, static_cast<float>(bx + 22), static_cast<float>(by + 11),
             TextStyle{.height = 19.0F,
                       .stroke_radius = 0.92F,
                       .tracking = 0.12F,
                       .color = sel ? c_gold : c_ink});
  };
  draw_hc_btn("ENTER BRIEFING", 214, 382, 268, model.selected_row == 0U,
              hover == TacticalBriefingHover::Deploy);
  draw_hc_btn("RETURN", 506, 382, 232, model.selected_row == 1U,
              hover == TacticalBriefingHover::Return);

  if (!model.campaign_stats_line.empty()) {
    FillRoundedRect(image, 332.0F, 208.0F, 372.0F, 24.0F, 3.5F, c_telem_bg,
                    c_edge, 1.3F);
    DrawCenteredFittedText(image, model.campaign_stats_line, 518.0F, 215.0F,
                           352.0F,
                           TextStyle{.height = 10.5F,
                                     .stroke_radius = 0.60F,
                                     .tracking = 0.12F,
                                     .color = c_ink});
  }
  if (!model.agency_medals_line.empty()) {
    FillRoundedRect(image, 76.0F, 432.0F, 808.0F, 34.0F, 4.0F, c_telem_bg,
                    c_gold, 1.4F);
    FillRect(image, 78, 437, 3, 24, c_gold);
    DrawCenteredFittedText(image, model.agency_medals_line, 482.0F, 443.0F,
                           772.0F,
                           TextStyle{.height = 11.5F,
                                     .stroke_radius = 0.64F,
                                     .tracking = 0.10F,
                                     .color = c_gold});
  }
  DrawCenteredText(image, "ENTER / CLICK  SELECT     ESC  RETURN", 480.0F,
                   488.0F,
                   TextStyle{.height = 11.5F,
                             .stroke_radius = 0.62F,
                             .tracking = 0.13F,
                             .color = c_ink});
}

constexpr std::size_t kMaximumBriefingTelemetryBytes = 256U;

[[nodiscard]] std::expected<void, std::string>
ValidateOptionalTelemetryLine(const std::string_view line,
                              const std::string_view field) {
  if (line.size() > kMaximumBriefingTelemetryBytes)
    return std::unexpected(std::string(field) + " exceeds the 256-byte limit");
  for (const unsigned char character : line) {
    if (character < 0x20U || character > 0x7eU)
      return std::unexpected(std::string(field) +
                             " must contain printable ASCII");
  }
  return {};
}

[[nodiscard]] std::expected<void, std::string>
ValidateLabel(const std::string_view label, const std::string_view field,
              const bool allow_empty) {
  if (!allow_empty && label.empty())
    return std::unexpected(std::string(field) + " must not be empty");
  if (label.size() > kTacticalMenuMaximumLabelBytes)
    return std::unexpected(std::string(field) + " exceeds the 24-byte limit");
  for (const unsigned char character : label) {
    if (character < 0x20U || character > 0x7eU)
      return std::unexpected(std::string(field) +
                             " must contain printable ASCII");
  }
  return {};
}

[[nodiscard]] std::expected<void, std::string>
ValidateModel(const TacticalMenuImageModel &model) {
  if (static_cast<std::uint8_t>(model.briefing_hover) >
      static_cast<std::uint8_t>(TacticalBriefingHover::ToggleRanks)) {
    return std::unexpected("briefing hover target is invalid");
  }
  switch (model.screen) {
  case TacticalMenuScreen::Title:
    if (model.selected_row > 2U)
      return std::unexpected("title selection is out of range");
    return {};
  case TacticalMenuScreen::CreateAgent:
    switch (model.create_agent_presentation) {
    case CreateAgentPresentation::Empty:
      if (model.selected_row != 0U)
        return std::unexpected("empty create-agent selection must be zero");
      return ValidateLabel(model.agent_name, "agent name", true);
    case CreateAgentPresentation::Ready:
    case CreateAgentPresentation::Confirmation:
      if (model.selected_row > 1U)
        return std::unexpected("create-agent selection is out of range");
      return ValidateLabel(model.agent_name, "agent name", false);
    default:
      return std::unexpected("create-agent presentation is invalid");
    }
  case TacticalMenuScreen::LoadAgent:
    if (model.saved_agent_count > kTacticalMenuMaximumSavedAgents)
      return std::unexpected("saved-agent count exceeds three entries");
    if (model.selected_row > model.saved_agent_count)
      return std::unexpected("load-agent selection is out of range");
    for (std::size_t index = 0U; index < model.saved_agent_count; ++index) {
      auto validated = ValidateLabel(model.saved_agent_labels[index],
                                     "saved-agent label", false);
      if (!validated)
        return validated;
    }
    return {};
  case TacticalMenuScreen::Briefing:
    if (model.selected_row > 1U)
      return std::unexpected("briefing selection is out of range");
    if (auto validated = ValidateLabel(model.mission_label, "mission label", true);
        !validated)
      return validated;
    if (auto validated = ValidateOptionalTelemetryLine(
            model.agency_rank_label, "agency rank label");
        !validated)
      return validated;
    if (auto validated = ValidateOptionalTelemetryLine(
            model.campaign_stats_line, "campaign stats line");
        !validated)
      return validated;
    if (auto validated = ValidateOptionalTelemetryLine(
            model.agency_medals_line, "agency medals line");
        !validated)
      return validated;
    if (auto validated = ValidateOptionalTelemetryLine(
            model.sub_view_tab_hint, "sub-view tab hint");
        !validated)
      return validated;
    if (model.sub_view_line_count > model.sub_view_lines.size())
      return std::unexpected("sub-view line count exceeds ten entries");
    if (auto validated = ValidateOptionalTelemetryLine(
            model.sub_view_heading, "sub-view heading");
        !validated)
      return validated;
    if (auto validated = ValidateOptionalTelemetryLine(
            model.sub_view_subheading, "sub-view subheading");
        !validated)
      return validated;
    for (std::size_t i = 0U; i < model.sub_view_line_count; ++i) {
      if (auto validated = ValidateOptionalTelemetryLine(
              model.sub_view_lines[i], "sub-view line");
          !validated)
        return validated;
    }
    return {};
  default:
    return std::unexpected("tactical menu screen is invalid");
  }
}
} // namespace

std::expected<DebugImage, std::string>
BuildTacticalMenuImage(const TacticalMenuImageModel &model) {
  static_assert(kTacticalMenuImageWidth != 0U &&
                kTacticalMenuImageHeight != 0U);
  static_assert(static_cast<std::size_t>(kTacticalMenuImageWidth) <=
                std::numeric_limits<std::size_t>::max() /
                    kTacticalMenuImageHeight / kChannelsPerPixel);
  auto validated = ValidateModel(model);
  if (!validated)
    return std::unexpected(validated.error());

  DebugImage image{
      .width = kTacticalMenuImageWidth,
      .height = kTacticalMenuImageHeight,
      .rgba8_pixels = std::vector<std::byte>(kMenuImageBytes),
  };
  if (model.high_contrast) {
    for (std::uint32_t y = 0U; y < image.height; ++y) {
      for (std::uint32_t x = 0U; x < image.width; ++x)
        SetOpaquePixel(image, x, y, Color{0U, 0U, 0U, 255U});
    }
  } else {
    FillBackground(image);
  }
  switch (model.screen) {
  case TacticalMenuScreen::Title:
    DrawTitleScreen(image, model);
    break;
  case TacticalMenuScreen::CreateAgent:
    DrawCreateAgentScreen(image, model);
    break;
  case TacticalMenuScreen::LoadAgent:
    DrawLoadAgentScreen(image, model);
    break;
  case TacticalMenuScreen::Briefing:
    DrawBriefingScreen(image, model);
    break;
  default:
    return std::unexpected("tactical menu screen is invalid");
  }
  return image;
}
} // namespace omega::runtime
