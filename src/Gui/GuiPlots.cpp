#include "imgui_internal.h"
#include "Gui.hpp"
#include "implot_internal.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace
{
ImPlotAxisFlags autoFitFlag(bool enabled)
{
	return enabled ? ImPlotAxisFlags_AutoFit : ImPlotAxisFlags_None;
}

void rememberAxisAutoFit(ImPlotAxis& axis, bool& enabled)
{
	enabled = (axis.Flags & ImPlotAxisFlags_AutoFit) != 0;
	axis.PreviousFlags = (axis.PreviousFlags & ~ImPlotAxisFlags_AutoFit) | autoFitFlag(enabled);
}

double ringValue(const double* data, uint32_t offset, uint32_t size, uint32_t index)
{
	if (size == 0)
		return 0.0;
	return data ? data[(offset + index) % size] : index;
}

uint32_t ringTimeLowerBound(const double* data, uint32_t offset, uint32_t count, double value)
{
	uint32_t lo = 0;
	uint32_t hi = count;
	while (lo < hi)
	{
		const uint32_t mid = lo + (hi - lo) / 2;
		if (ringValue(data, offset, count, mid) < value)
			lo = mid + 1;
		else
			hi = mid;
	}
	return lo;
}

std::string formatDouble(double value, int precision = -1)
{
	if (precision < 0)
		precision = GuiHelper::floatPrecision;
	std::ostringstream ss;
	ss << std::fixed << std::setprecision(precision) << value;
	return ss.str();
}

std::string formatTimeValue(double value)
{
	const double magnitude = std::abs(value);
	if (magnitude > 0.0 && magnitude < 0.001)
		return formatDouble(value * 1000000.0, 3) + " µs";
	if (magnitude > 0.0 && magnitude < 1.0)
		return formatDouble(value * 1000.0, 3) + " ms";
	return formatDouble(value, 3) + " s";
}

// Use ImPlot for hit testing and dragging, and draw the thin dashed ruler separately.
void drawCursorLine(ImDrawList& draw, ImVec2 first, ImVec2 last, bool horizontal, size_t index)
{
	const float scale = GuiHelper::contentScale;
	const float dash = (index == 0 ? 2.5f : 8.0f) * scale;
	const float gap = (index == 0 ? 3.0f : 6.0f) * scale;
	const float begin = horizontal ? first.x : first.y;
	const float extent = horizontal ? last.x : last.y;
	ImVec4 lineColor = GuiHelper::lightTheme ? ImGui::GetStyleColorVec4(ImGuiCol_Text) : GuiHelper::white;
	lineColor.w = 0.85f;
	const ImU32 color = ImGui::GetColorU32(lineColor);
	for (float pos = begin; pos < extent; pos += dash + gap)
	{
		const float end = std::min(pos + dash, extent);
		if (horizontal)
			draw.AddLine(ImVec2(pos, first.y), ImVec2(end, first.y), color);
		else
			draw.AddLine(ImVec2(first.x, pos), ImVec2(first.x, end), color);
	}
}

std::optional<uint32_t> nearestCursorSample(double x, ImPlotRange visible, bool timeAxis,
										   const double* samples, uint32_t offset, uint32_t count)
{
	if (count == 0 || !visible.Contains(x))
		return std::nullopt;
	if (!samples)
	{
		const double first = std::max(0.0, std::ceil(visible.Min));
		const double last = std::min(double(count - 1), std::floor(visible.Max));
		if (first > last)
			return std::nullopt;
		return static_cast<uint32_t>(std::clamp(std::round(x), first, last));
	}
	if (timeAxis)
	{
		const auto begin = ringTimeLowerBound(samples, offset, count, visible.Min);
		const auto end = ringTimeLowerBound(samples, offset, count, std::nextafter(visible.Max, INFINITY));
		if (begin >= end)
			return std::nullopt;
		const auto index = std::clamp(ringTimeLowerBound(samples, offset, count, x), begin, end - 1);
		if (index > begin && std::abs(ringValue(samples, offset, count, index - 1) - x) <
							  std::abs(ringValue(samples, offset, count, index) - x))
			return index - 1;
		return index;
	}

	std::optional<uint32_t> nearest;
	double distance = std::numeric_limits<double>::infinity();
	// XY X-values are not ordered, so examine each visible point.
	for (uint32_t i = 0; i < count; ++i)
	{
		const double value = ringValue(samples, offset, count, i);
		if (visible.Contains(value) && std::abs(value - x) < distance)
		{
			distance = std::abs(value - x);
			nearest = i;
		}
	}
	return nearest;
}

struct CursorSamples
{
	std::array<std::optional<uint32_t>, 2> indices{};
};

void drawSnappedPoints(const CursorSamples& cursors, const char* seriesLabel,
					   const double* xs, const double* ys, uint32_t offset, uint32_t count)
{
	const auto* item = ImPlot::GetItem(seriesLabel);
	if (!item || !item->Show)
		return;
	ImPlot::PushPlotClipRect();
	auto& draw = *ImPlot::GetPlotDrawList();
	const float radius = 3.0f * GuiHelper::contentScale;
	for (const auto index : cursors.indices)
		if (index && *index < count)
		{
			const double y = ringValue(ys, offset, count, *index);
			if (!std::isfinite(y))
				continue;
			const auto point = ImPlot::PlotToPixels(ringValue(xs, offset, count, *index), y);
			draw.AddCircleFilled(point, radius + 1.0f, IM_COL32(29, 29, 32, 255));
			draw.AddCircleFilled(point, radius, IM_COL32(250, 250, 250, 255));
		}
	ImPlot::PopPlotClipRect();
}

CursorSamples drawPlotCursors(Plot& plot, bool timeAxis, bool followTime,
									const double* samples, uint32_t offset, uint32_t count)
{
	CursorSamples result;
	if (!plot.cursorsEnabled)
		return result;

	const auto limits = ImPlot::GetPlotLimits();
	const bool showX = plot.cursorMode != Plot::CursorMode::Y_ONLY;
	const bool showY = plot.cursorMode != Plot::CursorMode::X_ONLY;
	const double shiftX = followTime && plot.cursorViewportStart ? limits.X.Min - *plot.cursorViewportStart : 0.0;
	plot.cursorViewportStart = followTime ? std::optional<double>(limits.X.Min) : std::nullopt;
	const ImVec2 first = ImPlot::GetPlotPos();
	const auto size = ImPlot::GetPlotSize();
	const ImVec2 last(first.x + size.x, first.y + size.y);
	const float pad = 5.0f * GuiHelper::contentScale;
	const ImVec4 hiddenLine(1, 1, 1, 0);
	const auto flags = ImPlotDragToolFlags_NoFit;
	std::array<double, 2> xs{}, ys{};

	for (size_t i = 0; i < 2; ++i)
	{
		const double fraction = (i + 1) / 3.0;
		if (showX)
		{
			double pos = plot.cursorX[i] ? *plot.cursorX[i] + shiftX : limits.X.Min + limits.X.Size() * fraction;
			if (followTime)
				pos = std::clamp(pos, limits.X.Min, limits.X.Max);
			auto selection = nearestCursorSample(pos, limits.X, timeAxis, samples, offset,
												 plot.snapToSample || timeAxis ? count : 0);
			double displayed = plot.snapToSample && selection ? ringValue(samples, offset, count, *selection) : pos;
			if (ImPlot::DragLineX(0x80 + static_cast<int>(i), &displayed, hiddenLine, 1.0f, flags))
			{
				pos = std::clamp(displayed, limits.X.Min, limits.X.Max);
				selection = nearestCursorSample(pos, limits.X, timeAxis, samples, offset,
												plot.snapToSample || timeAxis ? count : 0);
			}
			plot.cursorX[i] = pos;
			result.indices[i] = selection;
			xs[i] = plot.snapToSample && selection ? ringValue(samples, offset, count, *selection) : pos;
		}
		if (showY)
		{
			double pos = plot.cursorY[i].value_or(limits.Y.Min + limits.Y.Size() * fraction);
			if (ImPlot::DragLineY(0x80 + static_cast<int>(i), &pos, hiddenLine, 1.0f, flags))
				pos = std::clamp(pos, limits.Y.Min, limits.Y.Max);
			plot.cursorY[i] = pos;
			ys[i] = pos;
		}
	}

	auto& draw = *ImPlot::GetPlotDrawList();
	ImPlot::PushPlotClipRect();
	const auto labelColor = ImGui::GetColorU32(ImGuiCol_Text);
	float labelTop = first.y + pad;
	auto clampX = [&](float x, float width)
	{
		return std::clamp(x, first.x + pad, std::max(first.x + pad, last.x - width - pad));
	};
	if (showX)
	{
		const double dx = xs[1] - xs[0];
		const auto formatX = [&](double value) { return timeAxis ? formatTimeValue(value) : formatDouble(value); };
		const std::string firstText = "x0 = " + formatX(xs[0]);
		std::string secondText = "x1 = " + formatX(xs[1]) + "\ndx = " + formatX(dx);
		if (timeAxis && std::abs(dx) > 1e-12)
			secondText += "\n1/dt = " + formatDouble(1.0 / std::abs(dx), 1) + " Hz";
		const std::array<std::string, 2> labels = {firstText, secondText};
		float previousLeft = 0.0f, previousRight = 0.0f;
		for (size_t i = 0; i < 2; ++i)
		{
			const float x = ImPlot::PlotToPixels(xs[i], limits.Y.Min).x;
			if (x < first.x || x > last.x)
				continue;
			drawCursorLine(draw, ImVec2(x, first.y), ImVec2(x, last.y), false, i);
			const ImVec2 textSize = ImGui::CalcTextSize(labels[i].c_str());
			const bool left = xs[i] < xs[1 - i] || (xs[0] == xs[1] && i == 0);
			const float tx = clampX(left ? x - pad - textSize.x : x + pad, textSize.x);
			float ty = first.y + pad;
			if (i == 1 && tx < previousRight && tx + textSize.x > previousLeft)
				ty += ImGui::GetTextLineHeight() + pad;
			draw.AddText(ImVec2(tx, ty), labelColor, labels[i].c_str());
			previousLeft = tx;
			previousRight = tx + textSize.x;
			labelTop = std::max(labelTop, ty + textSize.y + pad);
		}
	}
	if (showY)
	{
		const double dy = ys[1] - ys[0];
		const double dx = xs[1] - xs[0];
		std::string secondText = "dy = " + formatDouble(dy) + "\ny1 = " + formatDouble(ys[1]);
		if (showX && std::abs(dx) > 1e-12)
			secondText = "dy/dx = " + formatDouble(dy / dx) + "\n" + secondText;
		const std::array<std::string, 2> labels = {"y0 = " + formatDouble(ys[0]), secondText};
		float previousTop = 0.0f, previousBottom = 0.0f;
		for (size_t i = 0; i < 2; ++i)
		{
			const float y = ImPlot::PlotToPixels(limits.X.Min, ys[i]).y;
			if (y < first.y || y > last.y)
				continue;
			drawCursorLine(draw, ImVec2(first.x, y), ImVec2(last.x, y), true, i);
			const auto& label = labels[i];
			const auto textSize = ImGui::CalcTextSize(label.c_str());
			const bool below = ys[i] < ys[1 - i] || (ys[0] == ys[1] && i == 0);
			const float bottom = std::max(labelTop, last.y - textSize.y - pad);
			float ty = std::clamp(below ? y + pad : y - pad - textSize.y, labelTop, bottom);
			if (i == 1 && ty < previousBottom && ty + textSize.y > previousTop)
			{
				const float above = previousTop - pad - textSize.y;
				ty = above >= labelTop ? above : std::min(previousBottom + pad, bottom);
			}
			// Right-align each row against the Y-side edge.
			for (size_t start = 0; start < label.size();)
			{
				const size_t end = label.find('\n', start);
				const char* lineEnd = end == std::string::npos ? label.data() + label.size() : label.data() + end;
				const float width = ImGui::CalcTextSize(label.data() + start, lineEnd).x;
				draw.AddText(ImVec2(clampX(last.x - width - pad, width), ty), labelColor, label.data() + start, lineEnd);
				ty += ImGui::GetTextLineHeight();
				if (end == std::string::npos)
					break;
				start = end + 1;
			}
			previousTop = ty - textSize.y;
			previousBottom = ty;
		}
	}
	ImPlot::PopPlotClipRect();

	return result;
}

void ensureDecreasingRange(double& minValue, double& maxValue)
{
	if (maxValue < minValue)
		std::swap(minValue, maxValue);
	if (maxValue == minValue)
	{
		minValue -= 0.5;
		maxValue += 0.5;
	}
}
} // namespace

void Gui::dragAndDropPlot(std::shared_ptr<Plot> plot)
{
	if (ImPlot::BeginDragDropTargetPlot())
	{
		if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("MY_DND"))
			plotsTree->addDroppedVariables(*plot, *payload);
		ImPlot::EndDragDropTarget();
	}
}

void Gui::drawPlots()
{
	drawPlotWindows();
}

void Gui::drawPlotWindows()
{
	auto activeGroup = plotGroupHandler->getActiveGroup();
	if (!activeGroup)
		return;

	std::vector<std::shared_ptr<Plot>> plots;
	for (auto& [name, plotElem] : *activeGroup)
	{
		if (plotElem.visibility && plotElem.plot)
			plots.push_back(plotElem.plot);
	}
	for (auto& plot : plots)
		drawPlotWindow(plot);
}

void Gui::drawPlotWindow(std::shared_ptr<Plot> plot)
{
	static std::set<std::string> seenWindows;
	const std::string windowName = plot->getName();
	const bool firstTime = !seenWindows.contains(windowName);
	if (firstTime)
	{
		const ImGuiID targetDock = plotDockSpaceId_ ? plotDockSpaceId_ : mainDockSpaceId_;
		const ImGuiWindowSettings* saved = ImGui::FindWindowSettings(ImHashStr(windowName.c_str()));
		const bool hasValidDock = saved && saved->DockId != 0 && ImGui::DockBuilderGetNode(saved->DockId) != nullptr;
		if (targetDock && !hasValidDock)
			ImGui::SetNextWindowDockID(targetDock, ImGuiCond_Once);
	}

	ImGuiWindowClass plotClass;
	plotClass.DockNodeFlagsOverrideSet = ImGuiDockNodeFlags_NoWindowMenuButton | ImGuiDockNodeFlags_NoCloseButton;
	ImGui::SetNextWindowClass(&plotClass);
	bool open = true;
	const bool isTable = plot->getType() == Plot::Type::TABLE;
	if (isTable)
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
	const bool visible = ImGui::Begin(windowName.c_str(), &open);
	if (isTable)
		ImGui::PopStyleVar();
	if (visible)
	{
		GuiHelper::drawDockFrame();
		if (firstTime)
			seenWindows.insert(windowName);

		if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) || !hasPlotCaptureRect_)
		{
			const ImVec2 pos = ImGui::GetWindowPos();
			const ImVec2 size = ImGui::GetWindowSize();
			plotCaptureX_ = pos.x;
			plotCaptureY_ = pos.y;
			plotCaptureW_ = size.x;
			plotCaptureH_ = size.y;
			hasPlotCaptureRect_ = true;
		}

		switch (plot->getType())
		{
			case Plot::Type::CURVE:
				drawPlotCurve(plot);
				break;
			case Plot::Type::BAR:
				drawPlotBar(plot);
				break;
			case Plot::Type::TABLE:
				drawPlotTable(plot);
				break;
			case Plot::Type::XY:
				drawPlotXY(plot);
				break;
		}
	}
	ImGui::End();

	if (!open)
		if (auto group = plotGroupHandler->getActiveGroup())
			group->setVisibility(windowName, false);
}

void Gui::drawPlotCurve(std::shared_ptr<Plot> plot)
{
	auto& time = *plot->getXAxisSeries();
	auto& seriesMap = plot->getSeriesMap();

	/* Snapshot buffers under the global acquisition lock. */
	mtx->lock();
	time.copyData();
	for (auto& [key, serPtr] : seriesMap)
		if (serPtr->visible)
			serPtr->buffer->copyData();
	const uint32_t offset = time.getOffset();
	const uint32_t size = time.getSize();
	mtx->unlock();

	const double latestTime = size > 0 ? ringValue(time.getFirstElementCopy(), offset, size, size - 1) : 0.0;
	const bool running = viewerDataHandler->getState() == DataHandlerBase::State::RUN;

	if (ImPlot::BeginPlot(plot->getName().c_str(), ImVec2(-1, -1), ImPlotFlags_NoTitle | ImPlotFlags_NoChild))
	{
		const ImGuiIO& io = ImGui::GetIO();
		auto* plotState = ImPlot::GetCurrentPlot();

		auto& xAxis = plotState->Axes[ImAxis_X1];
		auto& yAxis = plotState->Axes[ImAxis_Y1];
		const bool overPlot = ImGui::IsWindowHovered() && plotState->PlotRect.Contains(io.MousePos);
		const bool overAxes = ImGui::IsWindowHovered() &&
			(xAxis.HoverRect.Contains(io.MousePos) || yAxis.HoverRect.Contains(io.MousePos));
		const bool resume = running && overPlot && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
		if (resume)
			plot->followTime = true;
		else if (running && (overPlot || overAxes) &&
				 (io.MouseWheel != 0.0f || io.MouseWheelH != 0.0f ||
				  ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right) ||
				  ImGui::IsMouseClicked(ImGuiMouseButton_Middle)))
			plot->followTime = false;
		const bool following = running && plot->followTime;

		ImPlot::SetupAxis(ImAxis_X1, "时间 [s]", autoFitFlag(plot->xAutoFollow) |
						  (plot->xShowLabel ? ImPlotAxisFlags_None : ImPlotAxisFlags_NoLabel));
		ImPlot::SetupAxis(ImAxis_Y1, nullptr, autoFitFlag(plot->yAutoFit && !plot->yManualLimits));
		xAxis.AutoFitPaused = yAxis.AutoFitPaused = !following;

		const double viewportWidth = viewerDataHandler->getEffectiveViewportWidthMs() / 1000.0;
		if (!plotState->Initialized)
		{
			ImPlot::SetupAxisLimits(ImAxis_X1, 0.0, viewportWidth, ImPlotCond_Once);
			ImPlot::SetupAxisLimits(ImAxis_Y1, 0.0, 1.0, ImPlotCond_Once);
		}

		std::optional<ImPlotRange> triggerView;
		std::optional<double> triggerTime;
		{
			std::lock_guard lock(*mtx);
			if (plot->pendingTriggerView && plot->followTime)
				triggerView.emplace(plot->triggerViewStart, plot->triggerViewEnd);
			plot->pendingTriggerView = false;
			if (plot->hasTriggerTime)
				triggerTime = plot->triggerTime;
		}
		const bool frameMode = viewerDataHandler->isFrameCaptureActive() || viewerDataHandler->getSettings().recorderEnabled;
		if (triggerView)
			ImPlot::SetupAxisLimits(ImAxis_X1, triggerView->Min, triggerView->Max, ImPlotCond_Always);
		else if (following && size > 0)
		{
			if (frameMode)
			{
				const double endX = latestTime > 0.0 ? latestTime : 0.001;
				if (plot->xAutoFollow)
					ImPlot::SetupAxisLimits(ImAxis_X1, 0.0, endX, ImPlotCond_Always);
				else if (xAxis.Range.Max <= 0.0 || xAxis.Range.Min >= endX)
				{
					const double width = xAxis.Range.Size() > 0.0 ? xAxis.Range.Size() : endX;
					if (triggerTime && width < endX)
					{
						const double minX = std::clamp(*triggerTime - width * 0.5, 0.0, endX - width);
						ImPlot::SetupAxisLimits(ImAxis_X1, minX, minX + width, ImPlotCond_Always);
					}
					else
					{
						ImPlot::SetupAxisLimits(ImAxis_X1, 0.0, width, ImPlotCond_Always);
					}
				}
			}
			else
			{
				const double width = plot->xAutoFollow ? viewportWidth : xAxis.Range.Size();
				const double maxX = std::max(width, latestTime);
				ImPlot::SetupAxisLimits(ImAxis_X1, maxX - width, maxX, ImPlotCond_Always);
			}
		}

		if (plot->yManualLimits)
		{
			double yMin = plot->yManualMin;
			double yMax = plot->yManualMax;
			ensureDecreasingRange(yMin, yMax);
			ImPlot::SetupAxisLimits(ImAxis_Y1, yMin, yMax, ImPlotCond_Always);
		}
		else if (following && size > 0 && !plot->yAutoFit && plot->yAutoFitOnce && plot->pendingYFitOnce)
		{
			double dataMin = std::numeric_limits<double>::max();
			double dataMax = std::numeric_limits<double>::lowest();
			for (auto& [key, serPtr] : seriesMap)
			{
				if (!serPtr->visible)
					continue;
				const double* ys = serPtr->buffer->getFirstElementCopy();
				for (uint32_t i = 0; i < size; i++)
				{
					const double v = ringValue(ys, offset, size, i);
					dataMin = std::min(dataMin, v);
					dataMax = std::max(dataMax, v);
				}
			}
			if (dataMin <= dataMax)
			{
				ensureDecreasingRange(dataMin, dataMax);
				ImPlot::SetupAxisLimits(ImAxis_Y1, dataMin, dataMax, ImPlotCond_Always);
			}
			plot->pendingYFitOnce = false;
		}

		ImPlot::SetupFinish();
		if (resume)
		{
			// ImPlot normally fits both axes on a double-click.
			xAxis.FitThisFrame = false;
			yAxis.FitThisFrame = yAxis.IsAutoFitting();
			plotState->FitThisFrame = yAxis.FitThisFrame;
		}

		if (triggerTime)
			ImPlot::TagX(*triggerTime, GuiHelper::orange, "T %s", formatTimeValue(*triggerTime).c_str());

		plot->setIsHovered(ImPlot::IsPlotHovered());

		const double* times = time.getFirstElementCopy();
		const auto cursorSamples = drawPlotCursors(*plot, true, following, times, offset, size);
		const auto cursorSample = cursorSamples.indices[0];
		handleDragRect(0, plot->stats, ImPlot::GetPlotLimits());

		for (auto& [key, serPtr] : seriesMap)
		{
			if (!serPtr->visible)
				continue;

			const double* values = serPtr->buffer->getFirstElementCopy();
			const double markerValue = cursorSample ? ringValue(values, offset, size, *cursorSample) : 0.0;
			const std::string label = cursorSample ?
				key + " = " + plot->getSeriesValueString(key, markerValue) + "###" + key : key + "###" + key;

			ImPlot::SetNextLineStyle(ImVec4(serPtr->var->getColor().r, serPtr->var->getColor().g, serPtr->var->getColor().b, 1.0f));
			ImPlot::SetNextMarkerStyle(ImPlotMarker_Circle, 2.0f);
			ImPlot::PlotLine(label.c_str(), times, values, size, ImPlotLineFlags_None, offset, sizeof(double));
			if (plot->snapToSample)
				drawSnappedPoints(cursorSamples, label.c_str(), times, values, offset, size);
		}

		dragAndDropPlot(plot);
		ImPlot::EndPlot();
		rememberAxisAutoFit(plotState->Axes[ImAxis_X1], plot->xAutoFollow);
		if ((yAxis.Flags & ImPlotAxisFlags_AutoFit) != 0)
			plot->yManualLimits = false;
		if (!plot->yManualLimits)
			rememberAxisAutoFit(plotState->Axes[ImAxis_Y1], plot->yAutoFit);
	}
}

namespace
{
void setupXYAxes(const Plot& plot, const char* xLabel)
{
	ImPlot::SetupAxis(ImAxis_X1, xLabel, autoFitFlag(plot.xAutoFit));
	ImPlot::SetupAxis(ImAxis_Y1, nullptr, autoFitFlag(plot.yAutoFit));
}

void fitInitialXYData(Plot& plot, bool hasData)
{
	if (hasData && !plot.xyHasFitData)
	{
		ImPlot::SetNextAxesToFit();
		plot.xyHasFitData = true;
	}
}

void endXYPlot(Plot& plot)
{
	auto* plotState = ImPlot::GetCurrentPlot();
	ImPlot::EndPlot();
	rememberAxisAutoFit(plotState->Axes[ImAxis_X1], plot.xAutoFit);
	rememberAxisAutoFit(plotState->Axes[ImAxis_Y1], plot.yAutoFit);
}
}

void Gui::drawPlotXY(std::shared_ptr<Plot> plot)
{
	if (plot->getArrayDisplay())
	{
		drawPlotArray(plot);
		return;
	}
	auto& xSeries = *plot->getXAxisSeries();
	auto& seriesMap = plot->getSeriesMap();

	mtx->lock();
	xSeries.copyData();
	for (auto& [key, serPtr] : seriesMap)
		if (serPtr->visible)
			serPtr->buffer->copyData();
	const uint32_t offset = xSeries.getOffset();
	const uint32_t size = xSeries.getSize();
	mtx->unlock();

	if (ImPlot::BeginPlot(plot->getName().c_str(), ImVec2(-1, -1), ImPlotFlags_NoTitle | ImPlotFlags_NoChild))
	{
		Variable* xAxisVariable = plot->getXAxisVariable();
		std::string xLabel = xAxisVariable ? xAxisVariable->getName() : "";

		setupXYAxes(*plot, xLabel.c_str());
		if (size == 0)
		{
			ImPlot::SetupAxisLimits(ImAxis_X1, 0.0, 1.0, ImPlotCond_Once);
			ImPlot::SetupAxisLimits(ImAxis_Y1, 0.0, 1.0, ImPlotCond_Once);
		}
		fitInitialXYData(*plot, xAxisVariable && size > 0 &&
			std::any_of(seriesMap.begin(), seriesMap.end(), [](const auto& item) { return item.second->visible; }));

		plot->setIsHovered(ImPlot::IsPlotHovered());
		dragAndDropPlot(plot);

		const auto cursorSamples = drawPlotCursors(*plot, false, false, xSeries.getFirstElementCopy(), offset,
												   xAxisVariable ? size : 0);

		for (auto& [key, serPtr] : seriesMap)
		{
			if (!serPtr->visible)
				continue;

			ImVec4 color(serPtr->var->getColor().r, serPtr->var->getColor().g, serPtr->var->getColor().b, 1.0f);
			ImPlot::SetNextLineStyle(color);
			ImPlot::SetNextMarkerStyle(ImPlotMarker_Circle, plot->connectPoints ? 2.0f : 3.0f, color);
			if (plot->connectPoints)
				ImPlot::PlotLine(key.c_str(), xSeries.getFirstElementCopy(), serPtr->buffer->getFirstElementCopy(), size, ImPlotLineFlags_None, offset, sizeof(double));
			else
				ImPlot::PlotScatter(key.c_str(), xSeries.getFirstElementCopy(), serPtr->buffer->getFirstElementCopy(), size, ImPlotScatterFlags_None, offset, sizeof(double));
			if (plot->snapToSample)
				drawSnappedPoints(cursorSamples, key.c_str(), xSeries.getFirstElementCopy(), serPtr->buffer->getFirstElementCopy(), offset, size);
		}
		endXYPlot(*plot);
	}
}

void Gui::drawPlotArray(std::shared_ptr<Plot> plot)
{
	if (!ImPlot::BeginPlot(plot->getName().c_str(), ImVec2(-1, -1), ImPlotFlags_NoTitle | ImPlotFlags_NoChild))
		return;

	setupXYAxes(*plot, "数组下标");
	ImPlot::SetupAxisFormat(ImAxis_X1, "%.0f");
	ImPlot::SetupAxisZoomConstraints(ImAxis_X1, 1.0, HUGE_VAL);
	using Snapshot = std::pair<Plot::Series*, std::shared_ptr<const std::vector<double>>>;
	std::vector<Snapshot> snapshots;
	uint32_t maxLength = 0;
	for (const auto& [name, series] : plot->getSeriesMap())
	{
		if (!series->visible)
			continue;
		auto values = series->arrayValues.load();
		if (values && !values->empty())
		{
			maxLength = std::max(maxLength, static_cast<uint32_t>(values->size()));
			snapshots.emplace_back(series.get(), std::move(values));
		}
	}

	fitInitialXYData(*plot, maxLength > 0);
	plot->setIsHovered(ImPlot::IsPlotHovered());
	dragAndDropPlot(plot);
	const auto cursorSamples = drawPlotCursors(*plot, false, false, nullptr, 0, maxLength);
	for (const auto& [series, values] : snapshots)
	{
		const auto& color = series->var->getColor();
		const std::string name = series->var->getName();
		const auto size = static_cast<int>(values->size());
		const ImVec4 lineColor(color.r, color.g, color.b, 1.0f);
		ImPlot::SetNextLineStyle(lineColor);
		ImPlot::SetNextMarkerStyle(ImPlotMarker_Circle, plot->connectPoints ? 2.0f : 3.0f, lineColor);
		if (plot->connectPoints)
			ImPlot::PlotLine(name.c_str(), values->data(), size);
		else
			ImPlot::PlotScatter(name.c_str(), values->data(), size);
		if (plot->snapToSample)
			drawSnappedPoints(cursorSamples, name.c_str(), nullptr, values->data(), 0, static_cast<uint32_t>(size));
	}
	endXYPlot(*plot);
}

void Gui::drawPlotBar(std::shared_ptr<Plot> plot)
{
	auto& seriesMap = plot->getSeriesMap();

	if (ImPlot::BeginPlot(plot->getName().c_str(), ImVec2(-1, -1), ImPlotFlags_NoTitle | ImPlotFlags_NoChild))
	{
		std::vector<const char*> glabels;
		std::vector<double> positions;
		std::vector<double> values;

		float pos = 0.0f;
		uint32_t visibleCount = 0;
		for (const auto& [name, series] : seriesMap)
		{
			if (!series->visible)
				continue;
			glabels.push_back(name.c_str());
			positions.push_back(pos);
			values.push_back(series->buffer->getSize() > 0 ? series->buffer->getNewestValue() : 0.0);
			pos += 1.0f;
			visibleCount++;
		}
		glabels.push_back(nullptr);

		ImPlot::SetupAxes(NULL, "数值", 0, 0);
		ImPlot::SetupAxisLimits(ImAxis_X1, -1, visibleCount, ImPlotCond_Always);
		if (visibleCount > 0)
			ImPlot::SetupAxisTicks(ImAxis_X1, positions.data(), visibleCount, glabels.data());

		const double barSize = 0.5;
		size_t index = 0;
		for (auto& [name, series] : seriesMap)
		{
			if (!series->visible)
				continue;
			const double value = values[index];
			const ImVec4 color(series->var->getColor().r, series->var->getColor().g, series->var->getColor().b, 1.0f);
			ImPlot::SetNextLineStyle(color);
			ImPlot::SetNextFillStyle(color);
			ImPlot::PlotBars(name.c_str(), &positions[index], &value, 1, barSize);
			ImPlot::Annotation(positions[index], value / 2.0f, ImVec4(0, 0, 0, 0), ImVec2(0, -5 * GuiHelper::contentScale), true, "%s", formatDouble(value).c_str());
			index++;
		}
		plot->setIsHovered(ImPlot::IsPlotHovered());
		dragAndDropPlot(plot);
		ImPlot::EndPlot();
	}
}

void Gui::drawPlotTable(std::shared_ptr<Plot> plot)
{
	auto& seriesMap = plot->getSeriesMap();

	static std::map<std::string, std::string> writeInputs;

	const float scale = GuiHelper::contentScale;
	const bool showAddress = plot->addressColumnEnabled;
	const bool showSecondary = plot->secondaryWriteEnabled;
	const int columnCount = 4 + (showAddress ? 1 : 0) + (showSecondary ? 1 : 0);
	const ImGuiTableFlags flags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_PadOuterX |
								  ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_NoBordersInBody |
								  ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp |
								  ImGuiTableFlags_NoSavedSettings;

	ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2.0f * scale, 0.0f));
	if (ImGui::BeginTable(("table_" + plot->getName()).c_str(), columnCount, flags))
	{
		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableSetupColumn("名称", ImGuiTableColumnFlags_WidthStretch, 1.6f);
		ImGui::TableSetupColumn("类型", ImGuiTableColumnFlags_WidthFixed, 76 * scale);
		if (showAddress)
			ImGui::TableSetupColumn("地址", ImGuiTableColumnFlags_WidthFixed, 90 * scale);
		ImGui::TableSetupColumn("读取值", ImGuiTableColumnFlags_WidthStretch, 1.4f);
		ImGui::TableSetupColumn("写入值", ImGuiTableColumnFlags_WidthStretch, 1.4f);
		if (showSecondary)
			ImGui::TableSetupColumn("备用写入", ImGuiTableColumnFlags_WidthStretch, 1.4f);
		ImGui::TableNextRow(ImGuiTableRowFlags_Headers, ImGui::GetTextLineHeightWithSpacing());
		for (int index = 0; index < columnCount; ++index)
		{
			if (!ImGui::TableSetColumnIndex(index))
				continue;
			const char* label = ImGui::TableGetColumnName(index);
			const float space = ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(label).x;
			ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, std::floor(space * 0.5f)));
			ImGui::TableHeader(label);
		}

		const bool running = viewerDataHandler->getState() == DataHandlerBase::State::RUN;

		for (auto& [key, serPtr] : seriesMap)
		{
			if (!serPtr->visible)
				continue;

			Variable* var = serPtr->var;
			ImGui::TableNextRow();
			int column = 0;

			/* Name */
			ImGui::PushID(key.c_str());
			if (ImGui::TableSetColumnIndex(column++))
			{
				const float side = std::round(10.0f * scale);
				const float lineHeight = ImGui::GetTextLineHeight();
				ImGui::Dummy(ImVec2(side, lineHeight));
				ImVec2 topLeft = ImGui::GetItemRectMin();
				topLeft.y += std::floor((lineHeight - side) * 0.5f);
				ImGui::GetWindowDrawList()->AddRectFilled(topLeft, ImVec2(topLeft.x + side, topLeft.y + side),
														ImGui::GetColorU32(var->getColorU32()), 2.0f * scale);
				ImGui::SameLine();
				ImGui::TextUnformatted(key.c_str());
			}

			ImGui::TableSetColumnIndex(column++);
			ImGui::TextUnformatted(var->getTypeStr().c_str());

			/* Address */
			if (showAddress)
			{
				ImGui::TableSetColumnIndex(column++);
				ImGui::Text("0x%s", GuiHelper::intToHexString(var->getAddress()).c_str());
			}

			/* Read value */
			ImGui::TableSetColumnIndex(column++);
			const double rawValue = var->getValue();
			std::string valueStr = plot->getSeriesValueString(key, rawValue);
			if (var->hasCustomEnum())
			{
				const std::string label = var->getCustomEnumLabel(static_cast<int64_t>(std::llround(rawValue)));
				if (!label.empty())
					valueStr = label + " (" + valueStr + ")";
			}
			const bool highlight = plot->isValueHighlighted(rawValue);
			if (highlight)
			{
				const ImVec4 highlightBg = GuiHelper::lightTheme ? ImVec4(0.98f, 0.88f, 0.90f, 1.0f) : ImVec4(0.62f, 0.10f, 0.10f, 0.75f);
				ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, ImGui::GetColorU32(highlightBg));
				ImGui::PushStyleColor(ImGuiCol_Text, GuiHelper::lightTheme ? GuiHelper::errorTextColor() : ImVec4(1.0f, 0.86f, 0.86f, 1.0f));
			}
			const float textWidth = ImGui::GetContentRegionAvail().x;
			ImGui::Selectable((valueStr + "###readValue").c_str());
			if (highlight)
				ImGui::PopStyleColor();
			if (ImGui::IsItemHovered() && ImGui::CalcTextSize(valueStr.c_str()).x > textWidth)
				ImGui::SetTooltip("%s", valueStr.c_str());
			if (ImGui::BeginPopupContextItem("##formatMenu"))
			{
				using Format = Plot::displayFormat;
				const auto current = plot->getSeriesDisplayFormat(key);
				if (ImGui::MenuItem("十进制", nullptr, current == Format::DEC))
					plot->setSeriesDisplayFormat(key, Format::DEC);
				if (ImGui::MenuItem("十六进制", nullptr, current == Format::HEX))
					plot->setSeriesDisplayFormat(key, Format::HEX);
				if (ImGui::MenuItem("二进制", nullptr, current == Format::BIN))
					plot->setSeriesDisplayFormat(key, Format::BIN);
				ImGui::EndPopup();
			}

			auto writeVariable = [&](double valueToWrite, const char* columnName)
			{
				if (!running)
				{
					setStatusMessage("请先开始采样再写入变量", 2.0f);
					return;
				}
				if (!var->isWriteValueAllowed(valueToWrite))
				{
					setStatusMessage(var->getWriteRejectionReason(valueToWrite), 3.0f);
					return;
				}
				if (viewerDataHandler->writeSeriesValue(*var, valueToWrite))
					setStatusMessage(std::string("已写入 ") + key + " = " + formatDouble(valueToWrite, 3), 2.0f);
				else
					setStatusMessage(std::string("写入失败: ") + key + " (" + columnName + ")", 3.0f);
			};

			auto drawWriteCell = [&](const std::string& inputMapKey, const char* labelSuffix)
			{
				ImGui::BeginDisabled(!running || !var->getWriteEnabled());
				if (var->hasCustomEnum())
				{
					auto& enumEntries = var->getCustomEnum();
					std::vector<std::string> labels;
					int current = -1;
					for (size_t i = 0; i < enumEntries.size(); i++)
					{
						labels.push_back(enumEntries[i].label + " (" + std::to_string(enumEntries[i].value) + ")");
						if (enumEntries[i].value == static_cast<int64_t>(std::llround(rawValue)))
							current = static_cast<int>(i);
					}
					ImGui::SetNextItemWidth(-1);
					if (ImGui::Combo(labelSuffix, &current, labels))
						writeVariable(static_cast<double>(enumEntries[static_cast<size_t>(current)].value), "写入");
				}
				else
				{
					std::string& input = writeInputs[inputMapKey];
					ImGui::SetNextItemWidth(std::max(40.0f, ImGui::GetContentRegionAvail().x - 46.0f * GuiHelper::contentScale));
					bool submit = ImGui::InputText(labelSuffix, &input, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CharsDecimal, NULL, NULL);
					ImGui::SameLine(0.0f, 2.0f);
					if (ImGui::SmallButton(("写入##" + std::string(labelSuffix)).c_str()))
						submit = true;
					if (submit && !input.empty())
					{
						try
						{
							size_t pos = 0;
							const double valueToWrite = std::stod(input, &pos);
							if (pos != input.size())
								throw std::invalid_argument("invalid");
							writeVariable(valueToWrite, "写入");
						}
						catch (...)
						{
							setStatusMessage("无效的写入值", 2.0f);
						}
					}
				}
				ImGui::EndDisabled();
			};

			/* Write value */
			ImGui::TableSetColumnIndex(column++);
			drawWriteCell(plot->getName() + "//" + key, "##write");

			/* Secondary write value */
			if (showSecondary)
			{
				ImGui::TableSetColumnIndex(column++);
				drawWriteCell(plot->getName() + "//" + key + "//sec", "##secWrite");
			}

			if (!running && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("采样运行时才可写入变量");
			ImGui::PopID();
		}
		ImGui::EndTable();
	}
	ImGui::PopStyleVar();

	if (ImGui::BeginDragDropTarget())
	{
		if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("MY_DND"))
			plotsTree->addDroppedVariables(*plot, *payload);
		ImGui::EndDragDropTarget();
	}
	plot->setIsHovered(ImGui::IsWindowHovered());
}

void Gui::handleDragRect(uint32_t id, Plot::DragRect& dragRect, ImPlotRect plotLimits)
{
	if (dragRect.getState())
	{
		auto markerPosX0 = dragRect.getValueX0();
		auto markerPosX1 = dragRect.getValueX1();

		if (markerPosX0 == 0.0 && markerPosX1 == 0.0)
		{
			const double offset = (plotLimits.X.Max - plotLimits.X.Min) / 3.0;
			markerPosX0 = plotLimits.X.Min + offset;
			markerPosX1 = plotLimits.X.Min + 2.0 * offset;
			dragRect.setValueX0(markerPosX0);
			dragRect.setValueX1(markerPosX1);
		}

		const ImVec4 rangeColor = GuiHelper::lightTheme ? ImVec4(0.65f, 0.28f, 0.40f, 0.45f) : ImVec4(0.15f, 0.96f, 0.90f, 0.45f);
		ImPlot::DragRect(id, &markerPosX0, &plotLimits.Y.Min, &markerPosX1, &plotLimits.Y.Max, rangeColor, ImPlotDragToolFlags_NoFit);
		dragRect.setValueX0(markerPosX0);
		dragRect.setValueX1(markerPosX1);
	}
	else
	{
		dragRect.setValueX0(0.0);
		dragRect.setValueX1(0.0);
	}
}
