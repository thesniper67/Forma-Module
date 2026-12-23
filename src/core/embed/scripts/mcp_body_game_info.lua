
local lp = game:GetService("Players").LocalPlayer
return {
    place_id = game.PlaceId, game_id = game.GameId, job_id = game.JobId,
    place_version = game.PlaceVersion,
    local_player = lp and { name = lp.Name, user_id = lp.UserId } or nil,
}
