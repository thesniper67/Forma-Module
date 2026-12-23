local cam = workspace.CurrentCamera
if not cam then return { available = false } end
local pos = cam.CFrame.Position
local look = cam.CFrame.LookVector
return {
    available = true,
    position = { pos.X, pos.Y, pos.Z },
    look = { look.X, look.Y, look.Z },
    fov = cam.FieldOfView,
    viewport = { cam.ViewportSize.X, cam.ViewportSize.Y },
    camera_type = tostring(cam.CameraType),
    subject = cam.CameraSubject and cam.CameraSubject.Name or nil,
}
