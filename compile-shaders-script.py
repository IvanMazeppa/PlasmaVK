# compile_shaders.ps1
# PowerShell script to compile all Vulkan shaders with correct stages

Write-Host "Compiling Vulkan Shaders..." -ForegroundColor Green

# Create output directory if it doesn't exist
$outputDir = "shaders"
if (!(Test-Path $outputDir)) {
    New-Item -ItemType Directory -Path $outputDir | Out-Null
}

# Compile compute shader
Write-Host "Compiling particles.comp.glsl..." -ForegroundColor Yellow
glslc -fshader-stage=compute shaders/particles.comp.glsl -o shaders/particles.comp.spv
if ($?) {
    Write-Host "  ✓ Success" -ForegroundColor Green
} else {
    Write-Host "  ✗ Failed" -ForegroundColor Red
}

# Compile mesh shader (requires SPIR-V 1.5 for mesh shaders)
Write-Host "Compiling particles_billboard.mesh..." -ForegroundColor Yellow
glslc -fshader-stage=mesh --target-spv=spv1.5 shaders/particles_billboard.mesh -o shaders/particles_billboard.mesh.spv
if ($?) {
    Write-Host "  ✓ Success" -ForegroundColor Green
} else {
    Write-Host "  ✗ Failed" -ForegroundColor Red
}

# Compile vertex shader (fallback for non-mesh shader path)
Write-Host "Compiling particles_billboard.vert..." -ForegroundColor Yellow
glslc -fshader-stage=vert shaders/particles_billboard.vert -o shaders/particles_billboard.vert.spv
if ($?) {
    Write-Host "  ✓ Success" -ForegroundColor Green
} else {
    Write-Host "  ✗ Failed" -ForegroundColor Red
}

# Compile fragment shader
Write-Host "Compiling particles_billboard.frag..." -ForegroundColor Yellow
glslc -fshader-stage=frag shaders/particles_billboard.frag -o shaders/particles_billboard.frag.spv
if ($?) {
    Write-Host "  ✓ Success" -ForegroundColor Green
} else {
    Write-Host "  ✗ Failed" -ForegroundColor Red
}

# Compile volumetric shaders
Write-Host "Compiling fullscreen.vert..." -ForegroundColor Yellow
glslc -fshader-stage=vert shaders/fullscreen.vert -o shaders/fullscreen.vert.spv
if ($?) {
    Write-Host "  ✓ Success" -ForegroundColor Green
} else {
    Write-Host "  ✗ Failed" -ForegroundColor Red
}

Write-Host "Compiling volume_raymarch.frag..." -ForegroundColor Yellow
glslc -fshader-stage=frag shaders/volume_raymarch.frag -o shaders/volume_raymarch.frag.spv
if ($?) {
    Write-Host "  ✓ Success" -ForegroundColor Green
} else {
    Write-Host "  ✗ Failed" -ForegroundColor Red
}

Write-Host "`nShader compilation complete!" -ForegroundColor Green
Write-Host "Output files:" -ForegroundColor Cyan
Get-ChildItem -Path shaders/*.spv | ForEach-Object {
    Write-Host "  - $($_.Name) ($('{0:N0}' -f $_.Length) bytes)" -ForegroundColor Gray
}