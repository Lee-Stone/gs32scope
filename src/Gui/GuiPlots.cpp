#include "Gui.hpp"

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
double ringValue(const double* data, uint32_t offset, uint32_t size, uint32_t index)
{
	if (!data || size == 0)
		return 0.0;
	return data[(offset + index) % size];
}

uint32_t ringIndexForValue(const double* data, uint32_t offset, uint32_t size, double value)
{
	if (size == 0)
		return 0;
	uint32_t lo = 0;
	uint32_t hi = size - 1;
	while (lo < hi)
	{
		const uint32_t mid = lo + (hi - lo) / 2;
		const double midValue = ringValue(data, offset, size, mid);
		if (midValue < value)
			lo = mid + 1;
		else
			hi = mid;
	}
	if (lo > 0)
	{
		const double a = ringValue(data, offset, size, lo - 1);
		const double b = ringValue(data, offset, size, lo);
		if (std::fabs(a - value) < std::fabs(b - value))
			return lo - 1;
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
	return formatDouble(value, std::min(6, std::max(2, GuiHelper::floatPrecision)));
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
		{
			std::set<std::string>* selection = *(std::set<std::string>**)payload->Data;

			for (const auto& name : *selection)
				plot->addSeries(variableHandler->getVariable(name).get());
			selection->clear();
		}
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
	if (firstTime && mainDockSpaceId_)
		ImGui::SetNextWindowDockID(mainDockSpaceId_, ImGuiCond_Once);

	bool open = true;
	if (ImGui::Begin(windowName.c_str(), &open))
	{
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
		ImPlot::SetupAxis(ImAxis_X1, plot->xShowLabel ? "时间 [s]" : NULL, 0);
		const bool yAuto = plot->yAutoFit && !plot->yManualLimits;
		ImPlot::SetupAxis(ImAxis_Y1, NULL, yAuto ? ImPlotAxisFlags_AutoFit : 0);

		/* Scrolling the wheel during acquisition releases the time-axis lock; double click resumes it. */
		if (running && ImPlot::IsPlotHovered() && io.MouseWheel != 0.0f && plot->xAutoFollow)
			plot->xAutoFollow = false;
		if (running && ImPlot::IsPlotHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
			plot->xAutoFollow = true;

		if (plot->pendingTriggerView)
		{
			ImPlot::SetupAxisLimits(ImAxis_X1, plot->triggerViewStart, plot->triggerViewEnd, ImPlotCond_Always);
			plot->pendingTriggerView = false;
		}
		else if (running && plot->xAutoFollow)
		{
			const double viewportWidth = viewerDataHandler->getEffectiveViewportWidthMs() / 1000.0;
			const double maxX = std::max(viewportWidth, latestTime);
			const double minX = latestTime < viewportWidth ? 0.0 : maxX - viewportWidth;
			ImPlot::SetupAxisLimits(ImAxis_X1, minX, maxX, ImPlotCond_Always);
		}
		else if (size == 0)
		{
			ImPlot::SetupAxisLimits(ImAxis_X1, -1.0, 10.0, ImPlotCond_Once);
			ImPlot::SetupAxisLimits(ImAxis_Y1, -0.1, 0.1, ImPlotCond_Once);
		}

		if (plot->yManualLimits)
		{
			double yMin = plot->yManualMin;
			double yMax = plot->yManualMax;
			ensureDecreasingRange(yMin, yMax);
			ImPlot::SetupAxisLimits(ImAxis_Y1, yMin, yMax, ImPlotCond_Always);
		}
		else if (!plot->yAutoFit && plot->yAutoFitOnce && plot->pendingYFitOnce)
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

		if (plot->hasTriggerTime)
			ImPlot::TagX(plot->triggerTime, GuiHelper::orange, "T %.3f s", plot->triggerTime);

		plot->setIsHovered(ImPlot::IsPlotHovered());
		dragAndDropPlot(plot);

		const bool showX = plot->cursorMode == Plot::CursorMode::X_ONLY || plot->cursorMode == Plot::CursorMode::X_AND_Y;
		const bool showY = plot->cursorMode == Plot::CursorMode::Y_ONLY || plot->cursorMode == Plot::CursorMode::X_AND_Y;

		if (size > 0 && showX)
		{
			ImPlotRect plotLimits = ImPlot::GetPlotLimits();
			handleMarkers(0, plot->markerX0, plotLimits, [&]()
						  { ImPlot::Annotation(plot->markerX0.getValue(), plotLimits.Y.Max, ImVec4(0, 0, 0, 0), ImVec2(-10 * GuiHelper::contentScale, 0), true, "x0 %s", formatTimeValue(plot->markerX0.getValue()).c_str()); });
			handleMarkers(1, plot->markerX1, plotLimits, [&]()
						  {
				ImPlot::Annotation(plot->markerX1.getValue(), plotLimits.Y.Max, ImVec4(0, 0, 0, 0), ImVec2(10 * GuiHelper::contentScale, 0), true, "x1 %s", formatTimeValue(plot->markerX1.getValue()).c_str());
				const double dx = plot->markerX1.getValue() - plot->markerX0.getValue();
				ImPlot::Annotation(plot->markerX1.getValue(), plotLimits.Y.Max, ImVec4(0, 0, 0, 0), ImVec2(10 * GuiHelper::contentScale, 20 * GuiHelper::contentScale), true, "dx %s", formatTimeValue(dx).c_str());
				if (std::fabs(dx) > 1e-12)
					ImPlot::Annotation(plot->markerX1.getValue(), plotLimits.Y.Max, ImVec4(0, 0, 0, 0), ImVec2(10 * GuiHelper::contentScale, 40 * GuiHelper::contentScale), true, "1/dt %s Hz", formatDouble(1.0 / dx, 2).c_str()); });
			if (plot->snapToSample)
			{
				const double* ts = time.getFirstElementCopy();
				if (plot->markerX0.getState())
					plot->markerX0.setValue(ringValue(ts, offset, size, ringIndexForValue(ts, offset, size, plot->markerX0.getValue())));
				if (plot->markerX1.getState())
					plot->markerX1.setValue(ringValue(ts, offset, size, ringIndexForValue(ts, offset, size, plot->markerX1.getValue())));
			}
		}
		if (showY)
		{
			ImPlotRect plotLimits = ImPlot::GetPlotLimits();
			handleMarkers(2, plot->markerY0, plotLimits, [&]()
						  { ImPlot::Annotation(plotLimits.X.Max, plot->markerY0.getValue(), ImVec4(0, 0, 0, 0), ImVec2(-80 * GuiHelper::contentScale, -8 * GuiHelper::contentScale), true, "y0 %s", formatDouble(plot->markerY0.getValue()).c_str()); }, true);
			handleMarkers(3, plot->markerY1, plotLimits, [&]()
						  {
				ImPlot::Annotation(plotLimits.X.Max, plot->markerY1.getValue(), ImVec4(0, 0, 0, 0), ImVec2(-80 * GuiHelper::contentScale, 12 * GuiHelper::contentScale), true, "y1 %s", formatDouble(plot->markerY1.getValue()).c_str());
				ImPlot::Annotation(plotLimits.X.Max, plot->markerY1.getValue(), ImVec4(0, 0, 0, 0), ImVec2(-80 * GuiHelper::contentScale, 32 * GuiHelper::contentScale), true, "dy %s", formatDouble(plot->markerY1.getValue() - plot->markerY0.getValue()).c_str()); }, true);
		}
		handleDragRect(0, plot->stats, ImPlot::GetPlotLimits());

		for (auto& [key, serPtr] : seriesMap)
		{
			if (!serPtr->visible)
				continue;

			double markerValue = 0.0;
			bool haveMarkerValue = false;
			if (size > 0 && showX && plot->markerX0.getState())
			{
				const uint32_t idx = ringIndexForValue(time.getFirstElementCopy(), offset, size, plot->markerX0.getValue());
				markerValue = ringValue(serPtr->buffer->getFirstElementCopy(), offset, size, idx);
				haveMarkerValue = true;
			}

			std::string label = key;
			if (haveMarkerValue)
				label += " = " + plot->getSeriesValueString(key, markerValue);

			ImPlot::SetNextLineStyle(ImVec4(serPtr->var->getColor().r, serPtr->var->getColor().g, serPtr->var->getColor().b, 1.0f));
			ImPlot::SetNextMarkerStyle(ImPlotMarker_Circle, 2.0f);
			ImPlot::PlotLine(label.c_str(), time.getFirstElementCopy(), serPtr->buffer->getFirstElementCopy(), size, ImPlotLineFlags_None, offset, sizeof(double));

			if (haveMarkerValue && plot->markerX0.getState())
			{
				const double xp = plot->markerX0.getValue();
				ImPlot::SetNextMarkerStyle(ImPlotMarker_Circle, 3.0f, ImVec4(1, 1, 1, 1), 0.5f);
				ImPlot::PlotScatter("###point", &xp, &markerValue, 1);
			}
		}

		ImPlot::EndPlot();
	}
}

void Gui::drawPlotXY(std::shared_ptr<Plot> plot)
{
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

		ImPlot::SetupAxis(ImAxis_X1, xLabel.c_str(), ImPlotAxisFlags_AutoFit);
		ImPlot::SetupAxis(ImAxis_Y1, NULL, ImPlotAxisFlags_AutoFit);
		if (size == 0)
		{
			ImPlot::SetupAxisLimits(ImAxis_X1, -1, 10, ImPlotCond_Once);
			ImPlot::SetupAxisLimits(ImAxis_Y1, -0.1, 0.1, ImPlotCond_Once);
		}

		plot->setIsHovered(ImPlot::IsPlotHovered());
		dragAndDropPlot(plot);

		const bool showX = plot->cursorMode == Plot::CursorMode::X_ONLY || plot->cursorMode == Plot::CursorMode::X_AND_Y;
		const bool showY = plot->cursorMode == Plot::CursorMode::Y_ONLY || plot->cursorMode == Plot::CursorMode::X_AND_Y;
		if (size > 0 && showX)
		{
			ImPlotRect plotLimits = ImPlot::GetPlotLimits();
			handleMarkers(0, plot->markerX0, plotLimits, [&]()
						  { ImPlot::Annotation(plot->markerX0.getValue(), plotLimits.Y.Max, ImVec4(0, 0, 0, 0), ImVec2(-10 * GuiHelper::contentScale, 0), true, "x0 %s", formatDouble(plot->markerX0.getValue()).c_str()); });
			handleMarkers(1, plot->markerX1, plotLimits, [&]()
						  {
				ImPlot::Annotation(plot->markerX1.getValue(), plotLimits.Y.Max, ImVec4(0, 0, 0, 0), ImVec2(10 * GuiHelper::contentScale, 0), true, "x1 %s", formatDouble(plot->markerX1.getValue()).c_str());
				ImPlot::Annotation(plot->markerX1.getValue(), plotLimits.Y.Max, ImVec4(0, 0, 0, 0), ImVec2(10 * GuiHelper::contentScale, 20 * GuiHelper::contentScale), true, "dx %s", formatDouble(plot->markerX1.getValue() - plot->markerX0.getValue()).c_str()); });
		}
		if (showY)
		{
			ImPlotRect plotLimits = ImPlot::GetPlotLimits();
			handleMarkers(2, plot->markerY0, plotLimits, [&]()
						  { ImPlot::Annotation(plotLimits.X.Max, plot->markerY0.getValue(), ImVec4(0, 0, 0, 0), ImVec2(-80 * GuiHelper::contentScale, -8 * GuiHelper::contentScale), true, "y0 %s", formatDouble(plot->markerY0.getValue()).c_str()); }, true);
			handleMarkers(3, plot->markerY1, plotLimits, [&]()
						  {
				ImPlot::Annotation(plotLimits.X.Max, plot->markerY1.getValue(), ImVec4(0, 0, 0, 0), ImVec2(-80 * GuiHelper::contentScale, 12 * GuiHelper::contentScale), true, "y1 %s", formatDouble(plot->markerY1.getValue()).c_str());
				const double dy = plot->markerY1.getValue() - plot->markerY0.getValue();
				ImPlot::Annotation(plotLimits.X.Max, plot->markerY1.getValue(), ImVec4(0, 0, 0, 0), ImVec2(-80 * GuiHelper::contentScale, 32 * GuiHelper::contentScale), true, "dy %s", formatDouble(dy).c_str());
				if (showX)
				{
					const double dx = plot->markerX1.getValue() - plot->markerX0.getValue();
					if (std::fabs(dx) > 1e-12)
						ImPlot::Annotation(plotLimits.X.Max, plot->markerY1.getValue(), ImVec4(0, 0, 0, 0), ImVec2(-80 * GuiHelper::contentScale, 52 * GuiHelper::contentScale), true, "dy/dx %s", formatDouble(dy / dx).c_str());
				} }, true);
		}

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
		}
		ImPlot::EndPlot();
	}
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

		plot->setIsHovered(ImPlot::IsPlotHovered());
		dragAndDropPlot(plot);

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
		ImPlot::EndPlot();
	}
}

void Gui::drawPlotTable(std::shared_ptr<Plot> plot)
{
	auto& seriesMap = plot->getSeriesMap();

	static std::map<std::string, std::string> writeInputs;
	static std::map<std::string, std::string> secondaryInputs;

	const bool showAddress = plot->addressColumnEnabled;
	const bool showSecondary = plot->secondaryWriteEnabled;
	const int columnCount = 3 + (showAddress ? 1 : 0) + (showSecondary ? 1 : 0);
	const ImGuiTableFlags flags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter |
								  ImGuiTableFlags_BordersV | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp |
								  ImGuiTableFlags_NoSavedSettings;

	ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2.0f * GuiHelper::contentScale, 0.0f));
	if (ImGui::BeginTable(("table_" + plot->getName()).c_str(), columnCount, flags))
	{
		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableSetupColumn("名称", ImGuiTableColumnFlags_WidthStretch, 1.6f);
		if (showAddress)
			ImGui::TableSetupColumn("地址", ImGuiTableColumnFlags_WidthFixed, 90 * GuiHelper::contentScale);
		ImGui::TableSetupColumn("读取值", ImGuiTableColumnFlags_WidthStretch, 1.4f);
		ImGui::TableSetupColumn("写入值", ImGuiTableColumnFlags_WidthStretch, 1.4f);
		if (showSecondary)
			ImGui::TableSetupColumn("备用写入", ImGuiTableColumnFlags_WidthStretch, 1.4f);
		ImGui::TableHeadersRow();

		const bool running = viewerDataHandler->getState() == DataHandlerBase::State::RUN;

		for (auto& [key, serPtr] : seriesMap)
		{
			if (!serPtr->visible)
				continue;

			Variable* var = serPtr->var;
			ImGui::TableNextRow();
			int column = 0;

			/* Name */
			ImGui::TableSetColumnIndex(column++);
			ImGui::PushID(key.c_str());
			Variable::Color color = var->getColor();
			ImGui::ColorButton("##color", ImVec4(color.r, color.g, color.b, color.a), ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoTooltip, ImVec2(10 * GuiHelper::contentScale, 10 * GuiHelper::contentScale));
			ImGui::SameLine();
			ImGui::TextUnformatted(key.c_str());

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
				ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, ImGui::GetColorU32(ImVec4(0.62f, 0.10f, 0.10f, 0.75f)));
			ImGui::PushStyleColor(ImGuiCol_Text, highlight ? ImVec4(1.0f, 0.86f, 0.86f, 1.0f) : ImGui::GetStyle().Colors[ImGuiCol_Text]);
			ImGui::Selectable(valueStr.c_str(), false, ImGuiSelectableFlags_AllowDoubleClick);
			ImGui::PopStyleColor();
			if (!valueStr.empty() && var->getType() != Variable::Type::F32 && ImGui::BeginPopupContextItem("##formatMenu"))
			{
				int format = static_cast<int>(plot->getSeriesDisplayFormat(key));
				if (ImGui::RadioButton("十进制", &format, 0))
					plot->setSeriesDisplayFormat(key, Plot::displayFormat::DEC);
				if (ImGui::RadioButton("十六进制", &format, 1))
					plot->setSeriesDisplayFormat(key, Plot::displayFormat::HEX);
				if (ImGui::RadioButton("二进制", &format, 2))
					plot->setSeriesDisplayFormat(key, Plot::displayFormat::BIN);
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
		{
			std::set<std::string>* selection = *(std::set<std::string>**)payload->Data;
			for (const auto& name : *selection)
				plot->addSeries(variableHandler->getVariable(name).get());
			selection->clear();
		}
		ImGui::EndDragDropTarget();
	}
	plot->setIsHovered(ImGui::IsWindowHovered());
}

void Gui::handleMarkers(uint32_t id, Plot::Marker& marker, ImPlotRect plotLimits, std::function<void()> activeCallback, bool isY)
{
	if (marker.getState())
	{
		double markerPos = marker.getValue();
		bool initialized = true;
		if (isY)
		{
			if (markerPos == 0.0)
			{
				const double offset = (plotLimits.Y.Max - plotLimits.Y.Min) / 3.0;
				markerPos = plotLimits.Y.Min + ((id % 2 == 0) ? offset : 2.0 * offset);
			}
		}
		else
		{
			if (markerPos == 0.0)
			{
				const double offset = (plotLimits.X.Max - plotLimits.X.Min) / 3.0;
				markerPos = plotLimits.X.Min + ((id % 2 == 0) ? offset : 2.0 * offset);
			}
		}
		if (isY)
		{
			const ImVec4 color = (id == 2) ? ImVec4(1, 0.75f, 0.1f, 1) : ImVec4(0.4f, 0.9f, 0.4f, 1);
			ImPlot::DragLineY(id, &markerPos, color);
		}
		else
		{
			ImPlot::DragLineX(id, &markerPos, id == 0 ? ImVec4(1, 0, 0, 1) : ImVec4(0, 1, 1, 1));
		}
		marker.setValue(markerPos);
		activeCallback();
	}
	else
	{
		marker.setValue(0.0);
	}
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

		ImPlot::DragRect(id, &markerPosX0, &plotLimits.Y.Min, &markerPosX1, &plotLimits.Y.Max, ImVec4(0.15, 0.96, 0.9, 0.45), ImPlotDragToolFlags_NoFit);
		dragRect.setValueX0(markerPosX0);
		dragRect.setValueX1(markerPosX1);
	}
	else
	{
		dragRect.setValueX0(0.0);
		dragRect.setValueX1(0.0);
	}
}
